"""An audit offer its issuer refuses ("invalid scope") is never sent again as such; failed offers back off.

7 December 23:23: WIZZ's miner sent the same open audit offer every 5 s (about 6000 exchanges in a few
minutes), and WIZZ's issuer answered 400 invalid_scope each time. One report was a Gold already in block 194.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_audit_offer_refused.py
"""
import json
import os
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from threading import Lock
from time import monotonic, time
from types import SimpleNamespace
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host"),
                str(SOURCE.parent / "cpu_auditor/shared_service")]

import compact_audit_worker as worker  # noqa: E402
import light_ticket_cycle as cycle  # noqa: E402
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
        report = SimpleNamespace(chain="ab" * 32, request="c" * 64)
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

    def test_an_issuer_free_chain_sends_no_seed_offer(self):
        # Its reports keep an early proof and no salts: the seed offer only raised KeyError('salts'), printed as
        # "Gold audit needs attention" a few times an hour on WIZZ (9 Dec 2026). Open audits do that work.
        audit, tries = handoff(), []
        audit._ready = lambda path, inclusion, report: None
        audit._local_answers = lambda path, inclusion: [None, None]
        audit._open_audit_slots = lambda planned, head: tries.append(planned) or True
        path, state, _, inclusion = self.planned()
        free = SimpleNamespace(chain="1042aed3beff69a19b9aad347c404fb6a3ce7517b69df7f3a7ea67c1369254c5",
                               request="c" * 64)
        self.assertEqual(audit._missing_local_slots((path, state, free, inclusion), HEAD), ())
        self.assertEqual(tries, [])
        self.assertEqual(audit._missing_local_slots(self.planned(), HEAD), ())
        self.assertEqual(len(tries), 1, "an issuer chain still offers")

    def test_refused_offer_does_not_raise_nor_hold_the_others(self):
        audit, tries = self.run_offers(client.WorkAuditOfferRejected("invalid scope"), 3, 5.0)
        self.assertEqual(audit.messages, [])  # the line is written by _send_offer, once
        self.assertEqual(len(tries), 3)  # the network is spared by _send_offer, not by a pause


# RI-3: a refused offer is judged once, from what the miner already holds, and kept in its state.
OWNER = "0014" + "7a" * 20
IDENTITY = bytes(range(32))
REPORT = SimpleNamespace(chain="ab" * 32, request="c" * 64, owner=OWNER, identity=IDENTITY,
                         scientific_root="5" * 64)
BLOCKS = ["%02x" % n * 32 for n in range(0x10, 0x15)]  # successive heads
OPENING = dict(anchor="e" * 64, challenger="0014" + "11" * 20, nonce="9" * 64, report=IDENTITY[::-1].hex())
CONFIRMED = dict(miner_script=OWNER, report_root=IDENTITY[::-1].hex(), details_root=REPORT.scientific_root,
                 block="6" * 64, height=194, commitment_block="6" * 64, commitment_height=194)


class RetainedOffers:
    """A handoff with one retained report on the disk and an issuer that refuses chosen anchors."""

    def __init__(self, folder, *, early=True, settled=None, **extra):
        self.offers, self.refused_seeds, self.settled = [], set(), settled
        self.path = Path(folder) / "compact-audits" / "report.json"
        self.path.parent.mkdir()
        state = dict(genesis=REPORT.chain, request=REPORT.request, owner=OWNER, ticket="b" * 64, report_root="4" * 64,
                     **extra)
        if early:
            state.update(early_pledge=dict(anchor=OPENING["anchor"]), early_opening=OPENING)
        self.write(state)
        audit = self.audit = handoff()
        audit.cycle = SimpleNamespace(script=OWNER, sign=lambda message: "signed",
                                      _retained_report=lambda ticket, root: (None, dict(computed=dict(start="1", end="2"))))
        audit.client = SimpleNamespace(exchange_compact_audit=self.exchange,
                                       _assigned_work_gateway=self.no_gateway,
                                       settled_compact_report=self.settled_report)
        # The classic audit is built from the report's inclusion exactly as _audit does (stubbed math).
        audit._local_audit = lambda planned: (
            SimpleNamespace(report_block=planned[3]["block"], seed_block=planned[3]["seed"]["block"],
                            partitions=[[0, 1, 2, 3, 4], [5, 6, 7, 8, 9]]),
            SimpleNamespace(salts=["3" * 64] * 10), dict(start="1", end="2"))

    def write(self, state):
        self.path.write_bytes(json.dumps(state).encode())

    def state(self):
        return json.loads(self.path.read_bytes())

    @staticmethod
    def no_gateway(head, report):
        raise client.WorkServiceUnavailable("no assigned gateway")

    def settled_report(self, head, request, owner):
        if isinstance(self.settled, Exception):
            raise self.settled
        return self.settled

    def exchange(self, head, action, payload):
        job = payload["job"]
        self.offers.append((head, job["report_block"], job["seed_block"]))
        if job["seed_block"] in self.refused_seeds:
            raise client.WorkAuditOfferRejected("invalid scope")
        return dict(id=worker.job_id(job), auditor=OWNER, answer=None)

    def block(self, head, seed=None):
        """One pass of the audit loop at a new head, with the state as the disk holds it."""
        state = self.state()
        if "early_pledge" in state:
            planned = self.path, state, REPORT, state["early_opening"]
        else:
            planned = self.path, state, REPORT, dict(block="7" * 64, seed=dict(block=seed, material="8" * 64))
        self.audit._missing_local_slots(planned, head)


class RefusedOfferOutcome(unittest.TestCase):
    def test_settled_report_is_never_offered_again(self):
        with TemporaryDirectory() as folder:
            run = RetainedOffers(folder, settled=dict(CONFIRMED))
            run.refused_seeds.add(OPENING["anchor"])
            run.block(BLOCKS[0])
            self.assertEqual(len(run.offers), 1)
            for head in BLOCKS[1:4]:  # three new blocks
                run.block(head)
            self.assertEqual(len(run.offers), 1, "a settled Gold was offered again")
            self.assertEqual(run.audit.messages, [worker.OFFER_SETTLED])
            refusal = run.state()["offer_refusal"]
            self.assertEqual((refusal["outcome"], refusal["height"]), ("settled", 194))
            self.assertTrue(run.path.is_file(), "the report file must stay on the disk")
            self.assertEqual(run.state()["early_opening"], OPENING)

    def test_unsure_settlement_never_drops_the_report(self):
        for answer in (None, client.WorkConnectionError("down"), client.WorkConfirmedForAnotherMiner("other"),
                       dict(CONFIRMED, report_root="1" * 64), dict(CONFIRMED, details_root="1" * 64)):
            with TemporaryDirectory() as folder:
                run = RetainedOffers(folder, early=False, settled=answer)
                run.refused_seeds.add("e" * 64)
                run.block(BLOCKS[0], "e" * 64)
                self.assertEqual(run.state()["offer_refusal"]["outcome"], "anchor", answer)
                run.block(BLOCKS[1], "f" * 64)
                self.assertEqual(run.offers[-1][2], "f" * 64, answer)

    def test_unsettled_offer_is_rebuilt_on_the_anchor_of_the_next_head(self):
        with TemporaryDirectory() as folder:
            run = RetainedOffers(folder, early=False)
            run.refused_seeds.add("e" * 64)
            run.block(BLOCKS[0], "e" * 64)
            self.assertEqual(run.offers, [(BLOCKS[0], "7" * 64, "e" * 64)])
            self.assertEqual(run.audit.messages, [worker.OFFER_REANCHORED])
            self.assertEqual(run.state()["offer_refusal"]["scope"], ["7" * 64, "e" * 64])
            run.block(BLOCKS[1], "e" * 64)  # the old anchor is never sent again
            self.assertEqual(len(run.offers), 1)
            run.block(BLOCKS[2], "f" * 64)  # the anchor of this head
            self.assertEqual(run.offers[1:], [(BLOCKS[2], "7" * 64, "f" * 64)] * 2)  # both slots, once each
            run.block(BLOCKS[3], "f" * 64)
            self.assertEqual(len(run.offers), 5, "an accepted anchor is offered as before")
            self.assertEqual(run.audit.messages, [worker.OFFER_REANCHORED])

    def test_early_challenge_anchor_is_kept_until_its_issuer_renews_it(self):
        with TemporaryDirectory() as folder:
            run = RetainedOffers(folder)
            run.refused_seeds.add(OPENING["anchor"])
            for head in BLOCKS[:3]:
                run.block(head)
            self.assertEqual(len(run.offers), 1)
            self.assertEqual(run.audit.messages, [worker.OFFER_CHALLENGE_FIXED])
            state = run.state()
            state["early_opening"] = dict(OPENING, anchor="d" * 64)  # a renewed challenge
            run.write(state)
            run.block(BLOCKS[3])
            self.assertEqual(run.offers[-1], (BLOCKS[3], IDENTITY[::-1].hex(), "d" * 64))

    def test_hour_over_stops_the_early_offers(self):
        with TemporaryDirectory() as folder:
            run = RetainedOffers(folder, ticket_hour_ends=int(time()) - 10)
            run.refused_seeds.add(OPENING["anchor"])
            run.block(BLOCKS[0])
            state = run.state()
            self.assertEqual(state["offer_refusal"]["outcome"], "hour")
            state["early_opening"] = dict(OPENING, anchor="d" * 64)  # even a new anchor is not offered
            run.write(state)
            for head in BLOCKS[1:4]:
                run.block(head)
            self.assertEqual(len(run.offers), 1)
            self.assertEqual(run.audit.messages, [worker.OFFER_HOUR_OVER])
            self.assertTrue(run.path.is_file())

    def test_a_report_in_a_block_keeps_its_audits_after_the_hour(self):
        with TemporaryDirectory() as folder:
            run = RetainedOffers(folder, early=False, ticket_hour_ends=int(time()) - 10)
            run.refused_seeds.add("e" * 64)
            run.block(BLOCKS[0], "e" * 64)
            self.assertEqual(run.state()["offer_refusal"]["outcome"], "anchor")
            run.block(BLOCKS[1], "f" * 64)
            self.assertEqual(run.offers[-1][2], "f" * 64)

    def test_refused_retained_inclusion_is_not_used_again(self):
        state = dict(report_root="4" * 64, offer_refusal=dict(outcome="anchor", scope=["7" * 64, "e" * 64],
                                                             report_root="4" * 64))
        self.assertEqual(worker.CompactAuditHandoff._refused_scope(state), ["7" * 64, "e" * 64])
        # A marker of an earlier commitment (another report root) is not this report's.
        self.assertIsNone(worker.CompactAuditHandoff._refused_scope(dict(state, report_root="2" * 64)))
        self.assertFalse(worker.CompactAuditHandoff._offer_closed(dict(state, report_root="2" * 64)))


class TicketHourKept(unittest.TestCase):
    def test_hour_is_written_once_in_wall_clock_seconds(self):
        with TemporaryDirectory() as folder:
            ticket = object.__new__(cycle.LightTicketCycle)
            ticket.outbox = SimpleNamespace(root=Path(folder))
            ticket._report_state_lock = Lock()
            self.assertFalse(ticket._remember_ticket_hour("a" * 64, monotonic() + 100))  # nothing to write into
            path = worker.compact_report_path(Path(folder), "a" * 64)
            path.parent.mkdir()
            path.write_bytes(b'{"request": "x"}\n')
            self.assertTrue(ticket._remember_ticket_hour("a" * 64, monotonic() + 100))
            hour = worker.read_state(path)["ticket_hour_ends"]
            self.assertTrue(time() + 99 <= hour <= time() + 102)
            self.assertTrue(ticket._remember_ticket_hour("a" * 64, monotonic() + 5000))
            self.assertEqual(worker.read_state(path)["ticket_hour_ends"], hour, "hour E is never moved")


if __name__ == "__main__":
    unittest.main(verbosity=1)
