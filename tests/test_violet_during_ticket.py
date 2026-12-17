"""Alex, 17 Dec 2026: an audit a miner takes when its ticket starts stays violet while that ticket is searched.

The answer used to leave about thirty seconds after the audits were taken, before the ticket's search began,
so the violet stage was hardly ever on screen. The answer is still computed before the search, but it is sent
once the search ends: violet during the ticket, blue after it.
"""
import tempfile, time, threading, unittest
from pathlib import Path
from types import SimpleNamespace
import test_opening_place as public
import test_expired_self_reports as exp
from compact_audit_worker import CompactAuditHandoff, OpenAuditJob
from light_ticket_cycle import LightTicketCycle
from test_d40_reprise import report


class VioletDuringTicket(unittest.TestCase):
    def test_answer_leaves_after_the_search_not_before(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        home = Path(tmp.name)
        width = 250_000_000_000_000

        def scope(n):
            start = 150_000_000_000_000_000_000 + n * width
            return dict(start=str(start), end=str(start + width), target_numerator='29', target_denominator='1')

        piece = exp.reservation(20, public.OTHER, issued=int(time.time()))
        assignment = dict(scope(20), ticket=piece.ticket_hex(), request_id=piece.request,
                          assigned_ticket=piece.lease_wire(), range=20, issued_round=0)
        opening = public.signed_opening(public.TICKET, None)
        job = OpenAuditJob(opening, dict(scope(public.TICKET.range_number), ticket='1' * 64))
        status = dict(ready=True, head_hash=public.TIP, head_height=18, ticket_plan={'anchor': exp.ANCHOR})
        events = []

        def observe(*args, check_head, **kwargs):
            check_head(status)
            return public.TIP, assignment

        client = SimpleNamespace(door_dialogue=True, genesis=public.CHAIN, status=lambda: status,
                                 observe_planned_work=observe)
        cycle = LightTicketCycle(client, actor='offline', actor_script=public.OTHER,
                                 sign=lambda m: public.stand_in(public.OTHER, m), state=home,
                                 verify=lambda actor, msg, sig: public.stand_in(actor, msg) == sig)
        audit = CompactAuditHandoff(cycle, lambda partitions: [], cycle.verify, lambda note: None)
        audit.request_lookup = lambda **k: SimpleNamespace(asked_at=time.monotonic(), finished=threading.Event())
        prepare = iter([[job]])
        audit.prepare_audits = lambda *args: next(prepare, [])
        audit.replay_pending_replies = lambda stopping: None

        def compute(planned, submit=None):
            events.append('computed')
            submit(lambda: events.append('answer sent'))
            return True

        audit.compute = compute

        def search(ticket):
            events.append('ticket searched')
            return report(ticket)

        cycle.stream_planned(exp.ANCHOR, 0, search, lambda: False, audit_handoff=audit,
                             publish_report=lambda *a, **k: events.append('published'),
                             follow_gold_plan=True, round_limit=1)
        self.assertEqual(events[:2], ['computed', 'ticket searched'])
        self.assertIn('answer sent', events)
        self.assertGreater(events.index('answer sent'), events.index('ticket searched'),
                           "the answer leaves after the search: violet during the ticket")


if __name__ == '__main__':
    unittest.main()
