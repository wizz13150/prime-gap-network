"""Transport et moteur de calcul fictifs pour les refus du service Work."""
import json
from pathlib import Path
from time import perf_counter
from types import SimpleNamespace
from unittest.mock import patch

import test_audit_offer_refused as wire
import test_light_miner_keeps_going as plan
import desktop_light_worker as desktop
from self_reservations import lane_request
from ticket_intent import _id, _tagged_hash
from report_commitment import digest


def assignment(chain, number):
    request = lane_request(chain, chain, number)
    ticket = _tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request))
    start = 150_000_000_000_000_000_000 + number * 250_000_000_000_000
    return dict(genesis=chain, anchor=chain, range=str(number), start=str(start),
                end=str(start + 250_000_000_000_000), request_id=request,
                ticket_id=ticket, ticket=_id(ticket).hex(), target_numerator="55", target_denominator="2")


def engine(job):
    body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", start=job["start"], end=job["end"],
                positions=str(int(job["end"]) - int(job["start"])), ticket_id=job["ticket_id"],
                policy_sha256=job["threshold_policy"]["sha256"], counts=["1"] + ["0"] * 99, best=[])
    return dict(body=body, sha256=digest(body), network_accepted=False)


def empty_audits():
    return SimpleNamespace(replay_pending_replies=lambda stopping: None, try_one=lambda *a: None,
                           request_lookup=lambda **kw: None, withdraw_lookup=lambda: True, prepare_audits=lambda *a: ())


class Session:
    def __init__(self, path, actor, number, *, count=1, chain=plan.GENESIS, head=plan.HEAD):
        self.path, self.actor, self.number = Path(path), actor, number
        self.client = plan.client.LightWorkClient("https://offline.invalid", chain, "1" * 64,
                                                  observe_work_retry=self.observed)
        self.head = dict(ready=True, genesis=chain, head_hash=head, head_height=42,
                         ticket_plan=dict(anchor=chain), ticket_work_rounds=number + count,
                         early_gold_audits=True, work_issuer_ready=True, work_issuer=plan.ISSUERS[0],
                         work_epoch=dict(identity=plan.EPOCH, width=100, issuers=[plan.ISSUERS[0]]))
        self.client._status_observation = lambda **kw: (self.head, self.client.preferred_gateway)
        self.client._exchange_at = self.exchange
        self.requests, self.errors, self.waits, self.events, self.delivered = [], [], [], [], []
        self.miner = plan.cycle.LightTicketCycle(
            self.client, actor="offline", actor_script=actor, sign=lambda challenge: "AQ==", state=self.path,
            observe=lambda phase, work, root: self.events.append(phase), on_unassigned=self.events.append)
        self.failure = self.path / "supervisor/last-worker-failure.json"
        self.failure.parent.mkdir(parents=True, exist_ok=True)
        self.cursor = self.path / "planned-work-cursor.json"

    def observed(self, error):
        self.errors.append(desktop.store_worker_failure(self.path, error, retrying=True))

    def exchange(self, endpoint, method, route, schema, payload):
        if route != "/v1/planned-work" or method != "POST" or "ticket_authorization" not in payload:
            raise AssertionError("Unexpected route")
        self.requests.append(payload["round"])
        outcome = self.answer(payload)
        if isinstance(outcome, tuple):
            code, reason = outcome
            response = wire.Reply(code, dict(schema="PGN_LIGHT_ERROR_V1", error=reason))
        else:
            response = wire.Reply(200, dict(self.head, schema=schema, work=outcome))
        with patch.object(plan.client, "HTTPSConnection", wire.connection_answering(response)), \
                patch.object(plan.client, "certificate_key_pin", lambda ignored: endpoint[2]):
            return plan.client.LightWorkClient._exchange_at(self.client, endpoint, method, route, schema, payload)

    def publish(self, anchor, number, work, root, **kwargs):
        path = self.miner._planned_report_path(work["ticket"])
        if json.loads(path.read_bytes())["report_root"] != root:
            raise AssertionError("Publication lost its sealed report")
        self.delivered.append((number, work["range"]))

    def run(self, answer, stop, *, handoff=None):
        self.answer = answer
        end = perf_counter() + 5
        with patch.object(plan.cycle, "_wait_to_retry", lambda seconds, stopping, woken=None: self.waits.append(seconds)):
            self.miner.stream_gold_plans(self.client.genesis, self.number, engine,
                                         lambda: stop() or len(self.waits) > 10 or perf_counter() >= end,
                                         audit_handoff=handoff or empty_audits(), publish_report=self.publish)
