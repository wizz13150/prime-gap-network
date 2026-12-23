"""Offline Gold publication. Keep the qualified audit witness ahead of rosettes.

RPC, cryptography and the third scientific candidate are fixtures. The queue,
wire encoders, two-answer handoff, collection and publication are production code.
"""
from struct import pack
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_gold_production_cycle as m
import test_compact_gold_rosettes as r
import planned_gold_settlement as settlement
from gold_audit_proof import _field, _signature, rosette_claim
from horizon_gold_proof import compact
from open_gold_audits import BATCH_TAG, OpenReceipts
from ticket_intent import _id


def compact_receipt(opening, chosen):
    """Match the field lengths of EncodeCompactEarlyReceipt for an assigned Gold.
    The counted values, keys, signatures and opening bytes are from the M19 lab.
    """
    def field(text):
        raw = bytes.fromhex(text)
        return compact(len(raw)) + raw

    report = opening.report
    counts = bytes.fromhex(opening.opening)
    assert len(counts) == 161
    assert len(chosen) == 2 and all(a['actor'] not in (report.owner, opening.challenger) for a in chosen)
    return (b'PGN-EARLY-COUNT-1' + _id(report.request) + pack('<QI', report.range_number, report.round_index)
            + field(report.owner) + bytes.fromhex(report.scientific_root) + _field(_signature(opening.acknowledgement))
            + _id(opening.beacon) + field(opening.challenger) + _id(opening.nonce) + _field(_signature(opening.pledge))
            + counts[1:97] + b''.join(compact(int.from_bytes(counts[i:i+8], 'little')) for i in range(97,161,8))
            + b''.join(b'\x03' + field(a['actor']) + _field(_signature(a['signature'])) for a in chosen)
            + bytes.fromhex(report.assigned_ticket)).hex()


def entry(index, size):
    """Use the ordinary rosette wire encoder, with fixed-size unverified evidence."""
    item = r.Claim(index)
    report = SimpleNamespace(request=item.request, scientific_root='3a'*32)

    def wire(width):
        return rosette_claim(report, dict(verified=True, network_accepted=False, segment_index=2,
                         record_index=1, siblings=['cd'*32]*7, details_root=report.scientific_root,
                         segment_bytes="ee"*32, scientific_bytes="42"*width))

    width = size - len(wire(1)[1]) + 1
    width -= len(wire(width)[1]) - size
    item.key, item.entry = wire(width)
    assert len(item.entry) == size
    return item


class ReadyReceipt(unittest.TestCase):
    def measure(self, count, *, fill=True, returning=False, fallback=False, broken=False):
        case = m.ProductionCycle()
        self.addCleanup(case.doCleanups)
        case.setUp()
        case.expire()
        first = case.produce(1478)
        case.f.now += 300
        case.produce(1353)
        case.fixture.handoff.open_audit_round(case.f.g.tip)
        opening = case.service.openings[first][0]
        rpc = case.core.call

        def preview(method, args):
            result = rpc(method, args)
            if method == 'pgnpreviewearlyaudit' and len(args) == 7:
                value = compact_receipt(opening, args[6])
                case.core.receipts[value] = case.core.receipts[result['receipt_hex']]
                result['receipt_hex'] = value
            return result

        with patch.object(case.core, 'call', side_effect=preview):
            for actor in m.DRAW:
                case.answer(actor, opening)
                case.service.step()
        gateway = case.f.g
        receipt = case.service.collect(expected_head=gateway.tip)
        self.assertIsNotNone(receipt)
        self.assertTrue(bytes.fromhex(receipt).startswith(b'PGN-EARLY-COUNT-1'))
        gate = r.FakeGateway(r.FakeCore())
        gate.genesis = gateway.genesis
        queue = r.CompactGoldRosettes(gate, case.f.path)
        templates, sizes, initial = [], [], []
        original = gateway._call
        budget = settlement.publication_receipt_budget

        def call(method, args):
            if method == 'getpgnscientifictemplate':
                templates.append(args + [None] * (11 - len(args)))
                if fallback and len(templates) <= 2:
                    raise settlement.CoreObservationError("defer optional field")
            return original(method, args)

        def observe(proof, claim):
            initial.append(budget(proof, claim))
            return initial[-1]

        def queued(head, remaining, proof=None):
            sizes.append(remaining)
            if broken:
                raise settlement.CoreObservationError("relay not ready")
            if count:
                # The exact same input size for every version, independent of remaining.
                total = initial[-1] - 80 if fill else 1024
                width, extra = divmod(total, count)
                items = [entry(i+1, width + int(i < extra)) for i in range(count)]
                self.assertEqual(sum(len(c.entry) for c in items), total)
                gate.rpc.claims = {c.entry: c for c in items}
                gate.tip = 'ae'*32 if returning else head
                if returning:
                    gate.rpc.confirmed.update(c.gap for c in items)
                queue.stage(dict(head_hash=gate.tip, claims=r.script_of(*items)))
                anchor, gate.tip = gate.tip, head
                gate.rpc.confirmed.clear()
                gate._call = lambda method, args: dict(hash=anchor, confirmations=-1)
            return queue.for_block(head, remaining)

        gateway._call = call
        case.f.settlement.rosettes = SimpleNamespace(for_block=queued)
        case.f.now += 300
        lower = 150_000_000_000_000_000_001 + 1400 * 250_000_000_000_000
        with patch.dict(m.GAPS, {1400: (lower, 1312)}), patch.object(
                settlement, 'publication_receipt_budget', side_effect=observe):
            case.produce(1400)
        self.assertEqual(case.core.height, 443)
        self.assertEqual(len(templates), 3 if fallback else 1)
        script, witness = templates[0][9:11]
        reserved = len(receipt)//2
        if fallback:
            self.assertEqual([row[9:11] for row in templates], [[script, receipt], [script, None], [None, None]])
            for row in templates[1:]:
                self.assertEqual(row[:9], templates[0][:9])
                self.assertEqual(row[11:], templates[0][11:])
        pending = case.service.collect(expected_head=gateway.tip)
        carried = sum(c.entry in bytes.fromhex(script or '') for c in gate.rpc.claims.values())
        print('claims', count, 'return', returning, 'initial', initial[-1], 'remaining', sizes[-1],
              'input_body', sum(map(len, gate.rpc.claims)), 'output', len(script or '')//2,
              'receipt', reserved, 'witness', witness is not None, 'carried', carried)
        self.assertEqual(witness, receipt)
        self.assertEqual(pending, receipt if fallback else None)
        self.assertEqual(sizes, [initial[-1] - (reserved + 9 + 3)//4])
        self.assertLessEqual(4 * sizes[0] + reserved + len(compact(reserved)), 4 * initial[-1])
        if script is not None:
            size = len(script)//2
            self.assertLessEqual(size + len(compact(size)) + 8, sizes[0])
        untouched = queue.for_block(gateway.tip, initial[-1])
        self.assertEqual(bool(untouched), bool(count) and not broken)
        if count and not broken:
            self.assertEqual(untouched, r.script_of(*gate.rpc.claims.values()))
        return carried

    def test_one_large_claim_stays_queued_for_next_gold(self):
        self.assertEqual(self.measure(1), 0)

    def test_full_batch_makes_room_for_the_ready_receipt(self):
        self.assertEqual(self.measure(100), 99)

    def test_small_batch_and_witness_both_fit(self):
        self.assertEqual(self.measure(1, fill=False), 1)

    def test_rosette_unavailable_keeps_witness_and_gold(self):
        self.assertEqual(self.measure(0, broken=True), 0)

    def test_gold_and_fallback_order_are_unchanged(self):
        self.assertEqual(self.measure(1, fill=False, fallback=True), 1)


class WireBoundaries(unittest.TestCase):
    class Captured(Exception):
        pass

    def setUp(self):
        self.fx = case = m.ProductionCycle()
        self.addCleanup(case.doCleanups)
        case.setUp()
        case.expire()
        self.plan = case.f.settlement

        def capture(payload):
            self.payload = payload
            raise self.Captured

        with patch.object(self.plan, 'submit', side_effect=capture), self.assertRaises(self.Captured):
            case.produce(1478)
        self.tip = case.f.g.tip
        self.base = settlement.publication_receipt_budget(self.payload['proof'], self.payload['claim'])
        self.assertIsNone(self.payload['audit_receipts'])
        delegate = case.f.g._call

        def call(method, args):
            if method == 'getpgnscientifictemplate':
                self.args = args + [None] * (11 - len(args))
                raise self.Captured
            return delegate(method, args)
        case.f.g._call = call

    def check(self, witness, *, early=False):
        self.args = None
        observations = []
        def hold(head, budget, proof=None):
            self.assertEqual(head, self.tip)
            observations.append(budget)
        self.plan.rosettes = SimpleNamespace(for_block=hold)
        gateway = self.fx.f.g
        with patch.object(gateway, 'open_audits', None if early else self.fx.service), \
                patch.object(gateway, 'early_audit_challenges') as broker, \
                patch.object(self.fx.service, 'collect', return_value=witness) as issuer:
            broker.collect.return_value = witness
            with self.assertRaises(self.Captured):
                self.plan.submit(self.payload)
            if early:
                issuer.assert_not_called()
                self.assertEqual(broker.collect.call_args.args[-1], 4*self.base-9)
            else:
                broker.collect.assert_not_called()
                issuer.assert_called_once_with(self.payload['request_id'], 4*self.base-9, expected_head=self.tip)
        size = len(witness or '') // 2
        expected = self.base - ((size+9+3)//4 if witness else 0)
        self.assertEqual(observations, [expected] if expected else [])
        self.assertEqual(self.args[9:11], [None, witness])
        if witness:
            self.assertLessEqual(4*expected + size + len(compact(size)), 4*self.base)
            self.assertGreater(4*(expected+1) + size + 9, 4*self.base)

    def test_rounding_at_compactsize_transitions_and_zero_capacity(self):
        self.check(None)
        # Size boundaries only. Never submit the synthetic bytes to a node.
        for size in (252, 253, 254, 255, 256, 65535, 65536, 4*self.base-9):
            with self.subTest(size=size):
                self.check("ab"*size)
        self.check('cd'*650, early=True)

    def test_maximum_batch_size_and_receipt_count(self):
        receipts = OpenReceipts()
        for i in range(2501):
            receipts.add(f"{i+1:064x}", 'ab'*607)
        batch = receipts.collect(max_bytes=4*self.base-9)
        expected = BATCH_TAG + compact(2500) + (compact(607) + b'\xab'*607)*2500
        self.assertEqual(bytes.fromhex(batch), expected)
        self.check(batch)
