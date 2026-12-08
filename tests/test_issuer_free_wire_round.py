"""Issuer-free chain: the miner asks its node for round 0 only (bench 8, 8 December 2026).

A node of an issuer-free chain keeps one live reservation per owner and serves it as round 0;
planned_work_gateway refuses any other round, and so does Core (pgnpreviewticketlane). The miner's
cycle still counts its rounds locally (cursor, queue order). Before this, every ticket after the
first was refused with HTTP 400 and the miner stopped after one Gold.
An issuer chain keeps sending the miner's own round.
"""
from pathlib import Path
import sys
import unittest
from unittest import mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
import light_work_client  # noqa: E402
from gold_chain_rules import GENESIS_ISSUER_RULES, SELF_RESERVATION_RULES  # noqa: E402
from light_work_client import LightWorkClient  # noqa: E402

FREE, OLD = "3c" * 32, "7f" * 32
ANCHOR, HEAD, ME = "a1" * 32, "b2" * 32, "0014" + "11" * 20


def client(genesis):
    made = object.__new__(LightWorkClient)
    made.genesis = genesis
    made._owned_work = None
    return made


class WireRoundTest(unittest.TestCase):
    def setUp(self):
        patcher = mock.patch.object(light_work_client, "rules_for",
                                    lambda genesis: SELF_RESERVATION_RULES if genesis == FREE else GENESIS_ISSUER_RULES)
        patcher.start()
        self.addCleanup(patcher.stop)

    def sent_round(self, genesis, round_index):
        sent = []

        def exchange(method, route, schema, payload):
            sent.append(payload)
            raise RuntimeError("captured")

        made = client(genesis)
        made._exchange_with_gateway = exchange
        with self.assertRaises(RuntimeError):
            made.planned_work(ANCHOR, ME, round_index, HEAD, engine_contract=True)
        return sent[0]["round"]

    def test_issuer_free_chain_always_asks_round_zero(self):
        for local in (0, 1, 2, 57):
            self.assertEqual(self.sent_round(FREE, local), 0, local)

    def test_issuer_chain_keeps_the_miner_round(self):
        for local in (0, 1, 2, 57):
            self.assertEqual(self.sent_round(OLD, local), local)


if __name__ == "__main__":
    unittest.main()
