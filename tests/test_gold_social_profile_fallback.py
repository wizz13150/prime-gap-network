"""Gold Social on a peer whose Core has no profile leaderboard: the gateway must answer "unsupported here".

Horizon asks getpgnprofileleaderboard first and falls back to getpgnleaderboard only on a 400 invalid_scope.
An older Core answers "Method not found" (-32601); the gateway used to report core_observation_unavailable,
so testers saw "Verified Gold Social connection unavailable" while the plain leaderboard worked (7 Dec 2026)."""
from pathlib import Path
import sys
import unittest

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / 'src/engine/gold'), str(SOURCE / 'src/engine/runtime_host'), str(SOURCE / 'src/protocol')]
import gold_gateway_server as module
from horizon_core_rpc import CoreRpcError
from light_gateway import CoreObservationError, InvalidScope

GENESIS = '7f' * 32
HEAD = 'a' * 64


class Rpc:
    def __init__(self, missing):
        self.missing = missing

    def call(self, method, args=None):
        if method in self.missing:
            raise CoreRpcError(-32601, 'Method not found')
        if method == 'getpgnprofileleaderboard':
            return dict(genesis=GENESIS, bestblockhash=HEAD, profile_revision='b' * 64)
        return dict(genesis=GENESIS, bestblockhash=HEAD)


def gateway(missing=()):
    gate = object.__new__(module.GoldGateway)
    gate.rpc = Rpc(set(missing))
    gate.genesis = GENESIS
    gate._ready_head = lambda head, label: dict(genesis=GENESIS, head_hash=HEAD, head_height=122, ready=True)
    return gate


class ProfileLeaderboardFallback(unittest.TestCase):
    def ask(self, gate, method):
        return gate.social(dict(head_hash=HEAD, method=method, args=[0, 25]))

    def test_missing_profile_leaderboard_is_unsupported_here(self):
        with self.assertRaises(InvalidScope):
            self.ask(gateway({'getpgnprofileleaderboard'}), 'getpgnprofileleaderboard')

    def test_plain_leaderboard_still_answers_on_that_peer(self):
        answer = self.ask(gateway({'getpgnprofileleaderboard'}), 'getpgnleaderboard')
        self.assertEqual(answer['schema'], 'PGN_LIGHT_SOCIAL_V1')

    def test_profile_leaderboard_answers_when_present(self):
        answer = self.ask(gateway(), 'getpgnprofileleaderboard')
        self.assertEqual(answer['result']['profile_revision'], 'b' * 64)

    def test_other_missing_methods_stay_core_unavailable(self):
        with self.assertRaises(CoreObservationError):
            self.ask(gateway({'getpgnleaderboard'}), 'getpgnleaderboard')


if __name__ == '__main__':
    unittest.main()
