"""A13 — Un créneau à compléter passe avant un rapport neuf, sous le contrôle du Core."""
from contextlib import closing
import sqlite3

import test_compact_audit_take as fx


class CatchUp(fx.RelayTest):
    # Reuse the fixture's anchor for the admissible incomplete report.
    excluded, fresh = "1" * 64, "2" * 64
    excluded_anchor, fresh_anchor = "3" * 64, "4" * 64

    def core(self, method, arguments=None):
        if method == "getpgngoldticketplan" and len(arguments) == 2:
            tip, anchor = arguments
            self.assertEqual(tip, fx.TIP)
            self.probed.append(anchor)
            if anchor in (self.excluded_anchor, self.fresh_anchor):
                actors = [fx.OWNER, fx.AUDITOR if anchor == self.fresh_anchor else fx.OTHER]
                return dict(head_hash=tip, anchor=anchor, challenge_anchor=anchor, plan=fx.roster(*actors),
                            open_early_audit_answers=False)
        return super().core(method, arguments)

    def early_inclusion(self, head, job):
        result = super().early_inclusion(head, job)
        anchor = {self.excluded: self.excluded_anchor, self.fresh: self.fresh_anchor, fx.REQUEST: fx.ANCHOR}
        result["work"].update(request_id=job["request_id"], anchor=anchor[job["request_id"]])
        return result

    def slot(self, request, number):
        job = self.job(number, early=True, open_slot=True)
        return dict(job, request_id=request, report_block=self.reports[request])

    def test_native_ineligible_then_admissible_partial_before_older_fresh(self):
        self.probed = []
        self.native_actors.append(fx.AUDITOR)
        self.reports = {self.excluded: "5" * 64, self.fresh: "6" * 64, fx.REQUEST: fx.REPORT}
        with closing(sqlite3.connect(self.database)) as db, db:
            for request in (self.excluded, self.fresh):
                db.execute("INSERT INTO challenges (chain,request,head,owner,challenger,nonce,report,pledge,audit_deadline) "
                           "VALUES (?,?,?,?,?,?,?,?,?)", (fx.GENESIS, request, fx.SEED, fx.OWNER, fx.OTHER,
                                                         request, self.reports[request], "p", fx.START + fx.AUDIT_LEASE_SECONDS))

        # Offer the new report before the admissible incomplete one, but only to our target auditor.
        # Prepare first answers without letting the helper take that fresh slot.
        for request in (self.excluded, fx.REQUEST):
            if request == fx.REQUEST:
                self.offer(self.slot(self.fresh, 0))
                self.offer(self.slot(self.fresh, 1))
            self.offer(self.slot(request, 0))
            [first] = self.take(fx.OTHER, worker=fx.SECOND_WORKER, paired=True)["assignments"]
            self.assertEqual(first["job"], self.slot(request, 0))
            reply = self.relay.reply(dict(head_hash=fx.TIP, id=first["id"], answer=fx.SIGNATURE,
                                          signature=fx.SIGNATURE, lease=first["lease"]))
            self.assertTrue(reply["staged"])
            self.offer(self.slot(request, 1))
            self.now += 1

        self.probed.clear()
        [chosen] = self.take(fx.AUDITOR, limit=3, paired=True)["assignments"]
        self.assertEqual(chosen["job"], self.slot(fx.REQUEST, 1))
        self.assertIn(self.excluded_anchor, self.probed)
        self.assertIn(fx.ANCHOR, self.probed)
        [next_job] = self.take(fx.AUDITOR, limit=3, paired=True, worker=fx.SECOND_WORKER)["assignments"]
        self.assertEqual(next_job["job"], self.slot(self.fresh, 0))
