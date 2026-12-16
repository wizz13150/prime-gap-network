"""Beta 54. Keep the two-root wire until explicit relay retention, then carry it in a Gold template."""
from unittest.mock import patch
import unittest

from incident_catalogue_nuit import flow, prepare, restart
from compact_gold_rosettes import CompactGoldRosettes, claim_wire_key
from gold_audit_proof import ROSETTE_TAG, rosette_batch, rosette_claim
from gold_publication import pushed_payload
from horizon_gold_candidates import combined_scientific_root
from horizon_range_awards import gap_identity, rosette_claims
from light_work_client import WorkConnectionError
from test_rosette_restart import one_pass


def integer(n):
    payload = n.to_bytes((n.bit_length() + 7) // 8, "big")
    return bytes([len(payload)]) + payload


class CombinedClaims(unittest.TestCase):
    def setUp(self):
        c, piece, pairs = prepare(self)
        self.c, self.pairs = c, pairs[1:3]
        p, f = c.p, c.f
        self.assertTrue(c.fixture.publish()["accepted"])
        self.assertEqual(c.inclusion(piece.request)["height"], 441)
        self.report = c.core.reports[piece.request]
        _, parent, report, signature = p.client.stage_compact_report.call_args.args
        self.assertEqual(report, self.report)
        self.assertTrue(c.verify(report.owner, report.challenge(parent), signature))
        path = flow.audit.compact_report_path(p.root, piece.request)
        state = flow.audit.read_state(path)
        self.roots = state["rosette_root"], state["gold_membership_root"]
        self.assertEqual(report.scientific_root, combined_scientific_root(*self.roots))
        self.sealed = p.source.read_bytes()
        self.prepared = path.with_suffix(".json.rosettes")
        # A simulated settlement notice moves the original signed generation to idle delivery.
        c.fixture.handoff.rosette_builder = "offline"
        p.client.exchange_open_audit = lambda *a: dict(settled=[piece.request])
        c.fixture.handoff.open_audit_round(f.g.tip)
        self.assertTrue(path.with_suffix(".json.settled").is_file())
        self.assertFalse(path.exists())
        self.assertEqual(self.prepared.read_bytes(), b"")
        self.sent, self.confirmed, self.templates = [], set(), []
        self.evidence = {}
        self.entries = {}
        for record, (lower, gap) in enumerate(self.pairs):
            item = dict(verified=True, network_accepted=False, details_root=self.roots[0], segment_index=0,
                        record_index=record, siblings=[], segment_bytes="aa",
                        scientific_bytes=(b"PGN certified gap V2\0" + integer(lower) + integer(gap)).hex())
            self.evidence[str(lower)] = item
            key, raw = rosette_claim(report, dict(item, rosette_opened_roots=self.roots))
            self.assertEqual(claim_wire_key(raw), key)
            self.assertTrue(raw[35] & 0x80)
            self.assertEqual(raw[-64:], bytes.fromhex("".join(self.roots)))
            self.entries[gap_identity(lower, gap).hex()] = (key, raw)
        self.expected = rosette_batch(self.entries.values())
        self.builder = self.enterContext(patch.object(flow.audit, "build",
            side_effect=lambda helper, work, body, lower: self.evidence[lower]))
        native = c.core.call

        def rpc(method, args):
            if method == "getpgnrosetteclaims":
                head, script = args
                self.assertEqual(head, f.g.tip)
                self.assertEqual(script, self.expected)
                return dict(head=head, claims=[dict(gap=gap, entry=wire.hex(), request=piece.request,
                            confirmed=gap in self.confirmed) for gap, (_, wire) in self.entries.items()])
            if method == "getpgnscientifictemplate":
                self.templates.append(args[9])
            return native(method, args)

        c.core.call = f.g._call = rpc
        c.reader._exchange = self.exchange
        p.client.stage_rosette_claims = c.reader.stage_rosette_claims
        self.reopen_queue()

    def reopen_queue(self):
        f = self.c.f
        f.settlement.rosettes = self.queue = CompactGoldRosettes(f.g, f.path)

    def exchange(self, method, route, schema, payload):
        if route != "/v1/rosette-claims":
            return self.c.request(method, route, schema, payload)
        self.assertEqual((method, schema), ("POST", "PGN_LIGHT_ROSETTE_CLAIMS_V1"))
        self.assertEqual(payload, dict(head_hash=self.c.f.g.tip, claims=self.expected))
        self.assertEqual(self.prepared.read_bytes(), self.expected.encode("ascii"))
        self.sent.append(payload["claims"])
        if len(self.sent) == 1:  # Older relay can verify yet cannot promise retention.
            return dict(self.c.core.head(), schema=schema, verified=len(self.entries))
        result = self.queue.stage(payload)
        if len(self.sent) == 2:
            raise WorkConnectionError("ack lost after SQLite commit")
        return result

    def test_exact_claims_wait_for_retention_then_enter_the_next_template_once(self):
        c, f = self.c, self.c.f
        one_pass(restart(c))
        self.assertEqual(self.sent, [self.expected])
        self.assertEqual(self.prepared.read_bytes(), self.expected.encode("ascii"))
        self.assertIsNone(self.queue.for_block(f.g.tip, 100000))
        one_pass(restart(c))
        self.assertEqual(self.prepared.read_bytes(), self.expected.encode("ascii"))
        self.reopen_queue()
        self.assertEqual(self.queue.for_block(f.g.tip, 100000), self.expected)
        one_pass(restart(c))
        one_pass(restart(c))
        self.assertEqual(self.sent, [self.expected] * 3)
        self.assertFalse(self.prepared.exists())
        self.assertEqual(c.p.source.read_bytes(), self.sealed)
        self.assertEqual(self.builder.call_count, len(self.pairs))
        self.assertEqual(f.db.execute("SELECT COUNT(*) FROM compact_gold_rosette_claims").fetchone(), (2,))
        self.reopen_queue()
        f.now += 300
        c.p.builder.side_effect = None
        c.p.client.exchange_open_audit = c.exchange
        c.produce(1353)
        self.assertEqual(c.core.height, 442)
        self.assertEqual(self.templates, [self.expected])
        payload = pushed_payload(bytes.fromhex(self.templates[0]), ROSETTE_TAG)
        self.assertTrue(payload.startswith(b"PGN/GOLD-ROSETTE-CLAIMS/2\0"))
        self.assertEqual(list(rosette_claims(payload)), [(self.report.request, *p) for p in self.pairs])
        self.confirmed.update(self.entries)
        self.assertIsNone(self.queue.for_block(f.g.tip, 100000))
        self.assertEqual(f.db.execute("SELECT COUNT(*) FROM compact_gold_rosette_claims").fetchone(), (0,))

    def test_mismatched_opening_cannot_emit_a_claim(self):
        path = self.prepared.with_suffix(".settled")
        state = flow.audit.read_state(path)
        state["gold_membership_root"] = "ee" * 32
        path.write_bytes(flow.canonical_bytes(state))
        one_pass(restart(self.c))
        self.assertTrue(self.builder.called)
        self.assertFalse(self.sent)
        self.assertEqual(self.prepared.read_bytes(), b"")
        self.assertIn("attempts", next(self.prepared.parent.glob("*.attempts")).name)
        self.assertIsNone(self.queue.for_block(self.c.f.g.tip, 100000))
