"""An audit offer its issuer refuses ("invalid scope") is never sent again as such; failed offers back off.

7 December 23:23: WIZZ's miner sent the same open audit offer every 5 s (about 6000 exchanges in a few
minutes), and WIZZ's issuer answered 400 invalid_scope each time. One report was a Gold already in block 194.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_audit_offer_refused.py
"""
import json
import os
from pathlib import Path
import sys
from threading import Lock
from types import SimpleNamespace
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host"),
                str(SOURCE.parent / "cpu_auditor/shared_service")]

import compact_audit_worker as worker  # noqa: E402
import light_work_client as client  # noqa: E402

HEAD, NEXT = "a1" * 32, "b2" * 32
REFUSED = {"schema": "PGN_LIGHT_ERROR_V1", "error": "invalid_scope"}
ENDPOINT = ("wizz.example", 8443, "1" * 64)


class Reply:
    def __init__(self, status, body, kind="application/json"):
        self.status, self.data, self.kind = status, json.dumps(body).encode(), kind
        self.length = len(self.data)

    def getheader(self, name):
        return self.kind

    def read(self, limit):
        return self.data[:limit]

    def __enter__(self):
        return self

    def __exit__(self, *ignored):
        return False


def connection_answering(reply):
    def make(host, port, timeout=None, context=None):
        return SimpleNamespace(connect=lambda: None, sock=SimpleNamespace(getpeercert=lambda binary_form: b"cert"),
                               request=lambda *args, **kwargs: None, getresponse=lambda: reply,
                               close=lambda: None)
    return make


class ClientAnswer(unittest.TestCase):
    def exchange(self, reply, job):
        work = client.LightWorkClient("https://wizz.example", client.PRIVATE_FRESH_GOLD_GENESIS, "0" * 64)
        with mock.patch.object(client, "HTTPSConnection", connection_answering(reply)), \
                mock.patch.object(client, "certificate_key_pin", lambda certificate: ENDPOINT[2]):
            return work._exchange_at(ENDPOINT, "POST", "/v1/compact-audit-offer", "PGN_LIGHT_COMPACT_AUDIT_V1",
                                     {"job": job, "signature": "s", "head_hash": HEAD})

    def test_invalid_scope_is_final_for_signed_and_open_offers(self):
        for job in ({"request_id": "r"}, {"request_id": "r", "open": True}):
            with self.assertRaises(client.WorkAuditOfferRejected):
                self.exchange(Reply(400, REFUSED), job)
        self.assertTrue(issubclass(client.WorkAuditOfferRejected, client.WorkAuditPoolUnavailable))

    def test_other_refusals_are_unchanged(self):
        with self.assertRaises(client.WorkAuditPoolUnavailable) as caught:
            self.exchange(Reply(400, {"error": "other"}), {"open": True})
        self.assertNotIsInstance(caught.exception, client.WorkAuditOfferRejected)
        with self.assertRaises(client.WorkAuditPoolUnavailable):
            self.exchange(Reply(400, REFUSED, "text/plain"), {"open": True})
        with self.assertRaises(client.WorkConnectionError) as caught:
            self.exchange(Reply(400, {"error": "other"}), {"request_id": "r"})
        self.assertNotIsInstance(caught.exception, client.WorkAuditPoolUnavailable)


def handoff():
    audit = object.__new__(worker.CompactAuditHandoff)
    audit.messages = []
    audit.status = audit.messages.append
    audit._files = Lock()
    audit.auditors = ()
    return audit


JOB = dict(request_id="c" * 64, report_block="d" * 64, seed_block="e" * 64, slot=0, auditor="0014" + "7a" * 20,
           salts=[], start="1", end="2", reassign=True, early=True, open=True)


class SameRequestNeverTwice(unittest.TestCase):
    def test_refused_offer_is_not_sent_again_at_the_same_head(self):
        audit, sent = handoff(), []

        def send():
            sent.append(1)
            raise client.WorkAuditOfferRejected("invalid scope")

        for _ in range(5):
            with self.assertRaises(client.WorkAuditOfferRejected):
                audit._send_offer(HEAD, JOB, send)
        self.assertEqual(len(sent), 1, "the refused request went out again")
        self.assertEqual(audit.messages, [worker.OFFER_REFUSED])
        with self.assertRaises(client.WorkAuditOfferRejected):
            audit._send_offer(NEXT, JOB, send)  # rebuilt on the next block: sent once there
        self.assertEqual(len(sent), 2)
        with self.assertRaises(client.WorkAuditOfferRejected):
            audit._send_offer(HEAD, dict(JOB, slot=1), send)  # another offer is not held
        self.assertEqual(len(sent), 3)

    def test_accepted_offer_is_returned(self):
        self.assertEqual(handoff()._send_offer(HEAD, JOB, lambda: {"id": "x"}), {"id": "x"})


class Backoff(unittest.TestCase):
    def planned(self):
        report = SimpleNamespace(request="c" * 64)
        return Path("state.json"), {"report_root": "f" * 64}, report, {"inclusion": True}

    def run_offers(self, error, rounds, step):
        audit, clock, tries = handoff(), [1000.0], []
        audit._ready = lambda path, inclusion, report: None
        audit._local_answers = lambda path, inclusion: [None, None]

        def open_slots(planned, head):
            tries.append(clock[0])
            raise error

        audit._open_audit_slots = open_slots
        with mock.patch.object(worker, "monotonic", lambda: clock[0]):
            for _ in range(rounds):
                try:
                    audit._missing_local_slots(self.planned(), HEAD)
                except client.WorkConnectionError:
                    pass
                clock[0] += step
        return audit, tries

    def test_failed_offer_backs_off_up_to_ten_minutes(self):
        _, tries = self.run_offers(client.WorkConnectionError("HTTP 400"), 2000, 5.0)
        gaps = [b - a for a, b in zip(tries, tries[1:])]
        self.assertEqual(gaps[:4], [5.0, 10.0, 20.0, 40.0])
        self.assertEqual(max(gaps), worker.OFFER_RETRY_CEILING_SECONDS)
        self.assertLess(len(tries), 30, "an offer went out every 5 s")

    def test_refused_offer_does_not_raise_nor_hold_the_others(self):
        audit, tries = self.run_offers(client.WorkAuditOfferRejected("invalid scope"), 3, 5.0)
        self.assertEqual(audit.messages, [])  # the line is written by _send_offer, once
        self.assertEqual(len(tries), 3)  # the network is spared by _send_offer, not by a pause


if __name__ == "__main__":
    unittest.main(verbosity=1)
