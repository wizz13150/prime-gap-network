"""ARB. Startup stopped before assignment. The historical server reply is unknown.
The replies here are protocol controls, never observations of Robert's wallet or server.
"""
from contextlib import ExitStack, redirect_stdout
from io import StringIO
import json
import os
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from incident_gold_refus import desktop, plan, wire


OWNER = plan.ACTOR
IDENTITY = {"address": "offline-test-only", "script": OWNER}
STATUS = dict(schema="PGN_LIGHT_STATUS_V1", genesis=plan.GENESIS, ready=True,
              head_hash=plan.HEAD, head_height=42, work_issuer_ready=True)


class BeforeAssignment(unittest.TestCase):
    def setUp(self):
        self.home = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.profile = self.home / "profile.json"
        # One-shot private assignment. There is no miner, key, bundle or socket.
        self.profile.write_text(json.dumps(dict(
            schema="PGN_PRIVATE_LIGHT_WORKER_PROFILE_V1", kind="planned_ticket",
            anchor=plan.GENESIS, actor=IDENTITY["address"], actor_script=OWNER,
            gpu="GPU-"+"0"*36, architecture=86, round=17, continuous=False)), encoding="utf-8")
        self.before = self.profile.read_bytes()
        self.state = self.home / "work"
        self.last = self.state / "supervisor/last-worker-failure.json"

    def run_start(self, identity, code=None, reason=None):
        calls = []
        def request(method, route, body=None, headers=None):
            calls.append((method, route, json.loads(body) if body else {}))
            if len(calls) > 5:
                raise AssertionError("Unexpected retry at the startup boundary")

        def response():
            method, route, payload = calls[-1]
            if (method, route) == ("GET", "/v1/status"):
                return wire.Reply(200, STATUS)
            if (method, route) != ("POST", "/v1/planned-work") or code is None:
                raise AssertionError("Unexpected Work route")
            self.assertEqual(payload["head_hash"], STATUS["head_hash"])
            self.assertEqual(payload["actor_script"], OWNER)
            self.assertEqual(payload["round"], 17)
            return wire.Reply(code, {"schema":"PGN_LIGHT_ERROR_V1", "error":reason})

        conn = SimpleNamespace(connect=lambda:None, close=lambda:None, request=request,
                               getresponse=response, sock=SimpleNamespace(
                                   getpeercert=lambda binary_form:b"fixture"))
        output = StringIO()
        env = dict(PGN_HORIZON_LIGHT_PROFILE=str(self.profile),
                   PGN_HORIZON_LIGHT_ORIGIN="https://offline.invalid",
                   PGN_HORIZON_LIGHT_PIN="1"*64)
        argv = ["controlled-entry", "--state-root", str(self.state), "--bundle",
                str(self.home/"absent"), "--genesis", plan.GENESIS]
        with ExitStack() as stack:
            stack.enter_context(patch.dict(os.environ, env, clear=True))
            stack.enter_context(patch.object(sys, "argv", argv))
            # The UI command pipe is closed by the harness. No control thread starts.
            stack.enter_context(patch.object(desktop.threading, "Thread"))
            stack.enter_context(patch.object(desktop.subprocess, "Popen",
                side_effect=AssertionError("No subprocess may start")))
            stack.enter_context(patch.object(plan.client, "HTTPSConnection", return_value=conn))
            stack.enter_context(patch.object(plan.client.ssl, "create_default_context", return_value=object()))
            stack.enter_context(patch.object(plan.client, "certificate_key_pin", return_value="1"*64))
            wallet = stack.enter_context(patch.object(desktop, "Wallet")).return_value
            wallet.identity.return_value = identity
            stack.enter_context(redirect_stdout(output))
            self.assertEqual(desktop.main(), 1)
            wallet.identity.assert_called_once_with()
            wallet.sign_work.assert_not_called()
        self.assertEqual(self.profile.read_bytes(), self.before)
        self.assertFalse((self.state / "tickets").exists())
        self.assertFalse((self.state / "planned-work-cursor.json").exists())
        self.assertFalse((self.state / "pause.request").exists())
        return calls, [json.loads(line) for line in output.getvalue().splitlines()]

    def test_missing_wallet_stops_before_the_first_request(self):
        calls, log = self.run_start({})
        self.assertEqual(calls, [])
        self.assertIn("Set up the protected wallet", log[-1]["message"])
        self.assertFalse(self.last.exists())

    def test_profile_mismatch_never_becomes_a_work_refusal(self):
        calls, log = self.run_start(dict(IDENTITY, script="5120"+"2"*64))
        self.assertEqual(calls, [])
        self.assertIn("ValueError", log[-1]["message"])
        saved = json.loads(self.last.read_bytes())
        self.assertEqual(saved["type"], "ValueError")
        self.assertNotIn("work_observation", saved)

    def test_valid_local_identity_and_ready_peer_do_not_imply_assignment(self):
        calls, log = self.run_start(IDENTITY, 403, "actor_or_round_not_assigned")
        self.assertEqual([x[1] for x in calls], ["/v1/status", "/v1/status", "/v1/planned-work"])
        self.assertIn("no assignment for this wallet and round", log[-1]["message"])
        saved = json.loads(self.last.read_bytes())
        self.assertEqual(saved["type"], "WorkNotAssigned")
        self.assertNotIn("retrying", saved)
        self.assertEqual(saved["work_observation"]["http_status"], 403)
        self.assertEqual(saved["work_observation"]["route"], "/v1/planned-work")
        self.assertNotIn(OWNER, self.last.read_text(encoding="utf-8"))
        self.assertNotIn(IDENTITY["address"], self.last.read_text(encoding="utf-8"))
        self.assertNotIn("Set up the protected wallet", log[-1]["message"])


if __name__ == "__main__":
    unittest.main()
