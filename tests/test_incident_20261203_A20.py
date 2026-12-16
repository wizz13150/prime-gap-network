"""A20 — Le curseur restauré saute une seule fois le tour déjà audité."""
import json

from incident_reprise_a import WorkResume, fx


class AlreadyAudited(WorkResume):
    def test_restart_skips_only_the_authenticated_audited_round_and_keeps_old_proof(self):
        def step(limit):
            self.worker.stream_planned(fx.CHAIN, 0, self.engine, lambda: False, follow_gold_plan=True,
                                       round_limit=limit, publish_report=self.publish)
            return json.loads(self.cursor.read_bytes())["round"]

        self.assertEqual(step(1), 1)
        [(_, old, _, path, original)] = self.receipts
        self.assertEqual(old["range"], str(fx.RANGE))
        self.harness.home.settled = [fx.RANGE]
        self.harness.home.g.tip = fx.exp.BLOCK
        self.worker = self.harness.miner(full=True)
        calls = []
        send = self.worker.client._exchange_with_gateway

        def post(method, route, schema, payload):
            calls.append(payload["round"])
            if len(calls) == 1:
                return self.status_code(409, "round_already_audited", method, route, schema, payload)
            return send(method, route, schema, payload)

        self.worker.client._exchange_with_gateway = post
        self.assertEqual(step(3), 2)
        self.assertEqual(len(self.computed), 1)
        self.assertEqual(path.read_bytes(), original)
        self.assertEqual(step(3), 3)
        self.assertEqual(calls, [self.worker.client._wire_round(n) for n in (1, 2)])
        self.assertEqual(len(self.computed), 2)
        self.assertEqual([row[0] for row in self.receipts], [0, 2])
        self.assertEqual(self.receipts[1][1]["range"], str(fx.RANGE + 1))
        self.assertEqual(path.read_bytes(), original)

    def test_generic_head_conflict_never_advances_the_round(self):
        def changed(*args):
            return self.status_code(409, "head_changed", *args)

        self.worker.client._exchange_with_gateway = changed
        with self.assertRaises(fx.client.WorkHeadChanged):
            self.worker.stream_planned(fx.CHAIN, 0, self.engine, lambda: False, follow_gold_plan=True,
                                       round_limit=1, publish_report=self.publish)
        self.assertFalse(self.computed)
        self.assertFalse(self.cursor.exists())
