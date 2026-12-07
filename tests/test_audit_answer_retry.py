"""A retained Gold audit answer that its relay does not take must not loop every 2 s.

7 December (benxy031, Beta 66 then 68): one answer was retried every 2-3 s for about an hour,
500+ times, "Gold audit answer retained. Waiting to retry delivery." at every try, while the
other answers were delivered. Once its lease hour was over the miner stopped quietly but kept
the file, so the miner inventory said audits_to_deliver: 1 for good.

Now: each answer waits 2 s, then twice as long at each failure, up to one minute; an answer its
relay refuses, or whose lease is over, leaves the delivery folder under another name (never
deleted); the waiting line is written once per answer.
"""
import json
import sys
import tempfile
import unittest
from pathlib import Path
from threading import Lock
from types import SimpleNamespace
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
for path in ("src/engine/gold", "src/engine/runtime_host",
             "src/engine/cpu_auditor/shared_service", "src/protocol"):
    sys.path.insert(0, str(ROOT / path))

import compact_audit_worker as worker_module
import light_work_client as client_module
from compact_audit_worker import (ANSWER_EXPIRED, ANSWER_REFUSED, ANSWER_RETRY_LIMIT, ANSWER_WAITING,
                                  CompactAuditHandoff)
from light_work_client import WorkAuditAnswerRefused, WorkConnectionError, WorkServiceUnavailable
from report_commitment import canonical_bytes

GENESIS = client_module.PRIVATE_FRESH_GOLD_GENESIS
AUDITOR = "0014" + "7a" * 20
HEAD, SEED = "a1" * 32, "5e" * 32
WIZZ, ALEX = ("wizz.example", 8443, "1" * 64), ("alex.example", 8443, "2" * 64)
DELIVERED = "Gold audit answer delivered"
START = 1_800_000_000.0  # wall clock (time) at the start of each test
HOUR = 3600


class Relay:
    """Stands in for the relay that leased the audits: a scripted outcome for each answer."""

    def __init__(self, clock):
        self.clock, self.outcomes, self.asked = clock, {}, []

    def status(self, *, gateway=None):
        return dict(ready=True, head_hash=HEAD, head_height=177, genesis=GENESIS)

    def exchange_compact_audit(self, head_hash, action, payload, *, gateway=None):
        assert action == "reply" and head_hash == HEAD
        self.asked.append((self.clock[0], payload["id"], gateway))
        script = self.outcomes[payload["id"]]
        outcome = script.pop(0) if len(script) > 1 else script[0]
        if isinstance(outcome, BaseException):
            raise outcome
        return dict(ready=True, head_hash=head_hash, id=payload["id"], staged=True)

    def tries(self, identity):
        return [moment for moment, asked, _ in self.asked if asked == identity]


def busy():
    return WorkServiceUnavailable("Work-service connection failed")


class RetainedAnswers(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.answers = self.root / "compact-audit-answers"
        self.answers.mkdir()
        self.clock = [1000.0]  # monotonic seconds since the miner started
        self.relay = Relay(self.clock)
        client = SimpleNamespace(genesis=GENESIS, status=self.relay.status,
                                 exchange_compact_audit=self.relay.exchange_compact_audit)
        cycle = SimpleNamespace(client=client, outbox=SimpleNamespace(root=self.root), script=AUDITOR,
                                _report_state_lock=Lock(), sign=lambda challenge: "AA==")
        self.messages = []
        self.handoff = CompactAuditHandoff(cycle, None, None, self.messages.append)
        self.started = self.clock[0]
        self.spread = []
        for name, value in (("monotonic", lambda: self.clock[0]),
                            ("time", lambda: START + self.clock[0] - self.started),
                            ("uniform", self.uniform)):
            patcher = mock.patch.object(worker_module, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)
        self.jitter = "longest"

    def uniform(self, low, high):
        self.spread.append((low, high))
        return high if self.jitter == "longest" else low

    def retain(self, identity, lease, *, expires_in=HOUR, gateway=WIZZ, outcomes=(DELIVERED,)):
        """Write one answer as _compute_remote does, with the relay's outcomes for it."""
        retained = dict(genesis=GENESIS, actor=AUDITOR, gateway=list(gateway), seed=SEED,
                        expires_at=int(START + expires_in),
                        payload=dict(id=identity, lease=lease, answer="AA=="))
        path = self.answers / f"{identity}-{lease}.json"
        path.write_bytes(canonical_bytes(retained) + b"\n")
        self.relay.outcomes[identity] = list(outcomes)
        return path

    def to_deliver(self):
        """What src/diagnostics/miner_inventory.cpp reports as audits_to_deliver."""
        return len(list(self.answers.glob("*.json")))

    def run_miner(self, seconds, tick=2.0):
        """The ticket loop's replay thread: one pass every 2 s for `seconds` of its clock."""
        end = self.clock[0] + seconds
        while self.clock[0] < end:
            self.handoff.replay_pending_replies(lambda: False)
            self.clock[0] += tick

    def test_a_refused_answer_backs_off_then_leaves_the_folder(self):
        # The relay is slow for a while, then says it no longer holds the lease.
        identity = "1d" * 32
        path = self.retain(identity, "1e" * 32, outcomes=[busy()] * 8 + [WorkAuditAnswerRefused("invalid scope")])
        self.run_miner(30 * 60)
        tries = self.relay.tries(identity)
        self.assertEqual(len(tries), 9)  # instead of about 900 tries in 30 min
        waits = [later - earlier for earlier, later in zip(tries, tries[1:])]
        self.assertEqual(waits, [2.0, 4.0, 8.0, 16.0, 32.0, 60.0, 60.0, 60.0])
        self.assertEqual(self.messages, [ANSWER_WAITING, ANSWER_REFUSED])
        self.assertEqual(self.to_deliver(), 0)
        archived = list(self.answers.glob(path.name + ".refused-*"))
        self.assertEqual([item.name for item in archived], [f"{path.name}.refused-177"])  # head height
        # A file name holds 255 characters, including atomic_bytes' ".pending-<pid>-<thread>-<uuid>".
        self.assertLess(len(archived[0].name) + len(".pending-99999-99999999999-") + 32, 255)
        kept = json.loads(archived[0].read_bytes())
        self.assertEqual(kept["payload"]["id"], identity)
        self.assertIn("signature", kept["payload"])  # the signed answer is kept, never deleted
        self.assertEqual(self.handoff._answer_retries, {})
        self.run_miner(10 * 60)
        self.assertEqual(len(self.relay.tries(identity)), 9)

    def test_an_answer_that_outlives_its_lease_is_set_aside(self):
        # benxy031: the relay never took it, then the hour was over and the file stayed for good.
        identity = "2d" * 32
        path = self.retain(identity, "2e" * 32, expires_in=20 * 60, outcomes=[busy()])
        self.run_miner(30 * 60)
        self.assertLessEqual(len(self.relay.tries(identity)), 24)
        self.assertTrue(all(moment < self.started + 20 * 60 for moment in self.relay.tries(identity)))
        self.assertEqual(self.messages, [ANSWER_WAITING, ANSWER_EXPIRED])
        self.assertEqual(self.to_deliver(), 0)
        self.assertEqual([item.name for item in self.answers.iterdir()],
                         [f"{path.name}.expired-{int(START + 20 * 60)}"])

    def test_an_answer_found_expired_is_set_aside_without_asking(self):
        identity = "3d" * 32
        path = self.retain(identity, "3e" * 32, expires_in=-5)
        self.run_miner(2)
        self.assertEqual(self.relay.asked, [])
        self.assertEqual(self.messages, [ANSWER_EXPIRED])
        self.assertEqual(self.to_deliver(), 0)
        self.assertTrue(path.with_name(f"{path.name}.expired-{int(START - 5)}").is_file())

    def test_an_expired_answer_of_another_testnet_also_leaves(self):
        identity = "4d" * 32
        path = self.retain(identity, "4e" * 32, expires_in=-5)
        retained = json.loads(path.read_bytes())
        path.write_bytes(canonical_bytes(dict(retained, genesis="0b" * 32)) + b"\n")
        self.run_miner(2)
        self.assertEqual((self.relay.asked, self.to_deliver()), ([], 0))

    def test_a_passing_failure_then_delivery(self):
        identity = "5d" * 32
        path = self.retain(identity, "5e" * 32, outcomes=[busy(), busy(), DELIVERED])
        self.run_miner(30)
        tries = self.relay.tries(identity)
        self.assertEqual([later - earlier for earlier, later in zip(tries, tries[1:])], [2.0, 4.0])
        self.assertEqual(self.messages, [ANSWER_WAITING, DELIVERED])
        self.assertFalse(path.exists())
        self.assertEqual(list(self.answers.iterdir()), [])  # a delivered answer is done with
        self.assertEqual(self.handoff._answer_retries, {})

    def test_a_new_lease_starts_again_at_two_seconds(self):
        stuck, fresh = "6d" * 32, "7d" * 32
        self.retain(stuck, "6e" * 32, outcomes=[busy()])
        self.run_miner(5 * 60)
        self.assertEqual(self.handoff._answer_retries[self.answers / f"{stuck}-{'6e' * 32}.json"][0], 9)
        before = len(self.relay.tries(stuck))
        # Another audit is leased meanwhile: it is not held behind the stuck one.
        self.retain(fresh, "7e" * 32, outcomes=[busy(), DELIVERED])
        self.run_miner(6)
        self.assertEqual(len(self.relay.tries(fresh)), 2)
        self.assertLessEqual(len(self.relay.tries(stuck)) - before, 1)
        self.assertEqual(self.messages, [ANSWER_WAITING, ANSWER_WAITING, DELIVERED])
        self.assertEqual(self.to_deliver(), 1)

    def test_each_answer_goes_back_to_the_relay_that_leased_it(self):
        # Relays keep separate lease books: another relay would refuse a lease it never gave.
        identity = "8d" * 32
        self.retain(identity, "8e" * 32, gateway=ALEX, outcomes=[busy()] * 3 + [DELIVERED])
        self.run_miner(60)
        self.assertEqual({gateway for _, _, gateway in self.relay.asked}, {ALEX})

    def test_waits_are_spread_and_bounded(self):
        identity = "9d" * 32
        path = self.retain(identity, "9e" * 32, outcomes=[busy()])
        waits = []
        for jitter in ("longest", "shortest"):
            self.jitter = jitter
            self.handoff._answer_retries.clear()
            for _ in range(8):
                self.handoff._retry_remote(path)
                waits.append(self.handoff._answer_retries[path][1] - self.clock[0])
        self.assertEqual(waits[:8], [2.0, 4.0, 8.0, 16.0, 32.0, 60.0, 60.0, 60.0])
        self.assertEqual(waits[8:], [1.5, 3.0, 6.0, 12.0, 24.0, 45.0, 45.0, 45.0])
        self.assertTrue(all(wait <= ANSWER_RETRY_LIMIT for wait in waits))
        self.assertTrue(all(spread == (0.75, 1.0) for spread in self.spread))

    def test_a_malformed_file_waits_too(self):
        broken = self.answers / f"{'ad' * 32}-{'ae' * 32}.json"
        broken.write_bytes(b"{not json")
        self.run_miner(5 * 60)
        self.assertEqual(self.messages, [ANSWER_WAITING])
        self.assertEqual(self.handoff._answer_retries[broken][0], 9)


class Reply:
    def __init__(self, status, body):
        self.status, self.body, self.length = status, body, len(body)

    def __enter__(self):
        return self

    def __exit__(self, *ignored):
        return False

    def getheader(self, name):
        return "application/json" if name == "Content-Type" else None

    def read(self, limit):
        return self.body[:limit]


class Connection:
    answer = None

    def __init__(self, host, port, timeout, context):
        self.sock = mock.Mock()
        self.sock.getpeercert.return_value = b"certificate"

    def connect(self):
        pass

    def request(self, *ignored, **named):
        pass

    def getresponse(self):
        return Connection.answer

    def close(self):
        pass


class ClientNamesTheRefusal(unittest.TestCase):
    """The relay answers 400 "invalid_scope" when it no longer holds the lease (compact_audit_relay.reply)."""

    def setUp(self):
        for target, value in (("HTTPSConnection", Connection), ("certificate_key_pin", lambda certificate: "1" * 64)):
            patcher = mock.patch.object(client_module, target, value)
            patcher.start()
            self.addCleanup(patcher.stop)
        self.client = client_module.LightWorkClient("https://wizz.example:8443", GENESIS, "1" * 64)
        self.payload = dict(id="1d" * 32, lease="1e" * 32, answer="AA==", signature="AA==")

    def reply(self, payload=None):
        return self.client.exchange_compact_audit(HEAD, "reply", payload or self.payload,
                                                  gateway=self.client.preferred_gateway)

    def test_invalid_scope_is_a_refusal(self):
        Connection.answer = Reply(400, b'{"schema":"PGN_LIGHT_ERROR_V1","error":"invalid_scope"}')
        with self.assertRaises(WorkAuditAnswerRefused) as caught:
            self.reply()
        self.assertIsInstance(caught.exception, WorkConnectionError)  # other callers unchanged
        self.assertEqual(caught.exception.observation["http_status"], 400)

    def test_other_answers_are_not_a_refusal(self):
        for answer, expected in ((Reply(400, b'{"schema":"PGN_LIGHT_ERROR_V1","error":"invalid_json"}'),
                                  WorkConnectionError),
                                 (Reply(503, b""), WorkServiceUnavailable),
                                 (Reply(409, b""), WorkServiceUnavailable)):
            with self.subTest(status=answer.status):
                Connection.answer = answer
                with self.assertRaises(expected) as caught:
                    self.reply()
                self.assertNotIsInstance(caught.exception, WorkAuditAnswerRefused)


if __name__ == "__main__":
    unittest.main()
