"""H77–80. Test first offer under controlled delivery, not the historical cause.

D11 gives the seven non-winners, their roots, beacon hashes, sampled positions
and settlement heights. Owners, batches, signed replies and timing of delivery
use the offline Dialogue fixture. Reboot covers the owner worker and its gateway.
"""
from dataclasses import replace

from incident_audits_dialogue import Dialogue, OpeningKind, f, report, subject
from incident_gold_d11 import BLOCKS, REPORTS, request
from relay_open_audits import SETTLE_DEPTH


class CatchUp(Dialogue):
    def replay(self, restart):
        self.core.chain.update(BLOCKS)
        # A previous real exchange in the fixture. Keep its exact receipt and
        # the owner's record while later arrivals share the same service.
        prior = report(7000)
        self.core.include(prior, 75)
        old_file = self.retain(prior)
        self.start([prior], 86)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 1)
        self.finish({prior.request})
        service = self.b.open_audits
        prior_receipt = service.receipt_pieces[prior.request]

        dates = {304:(80,88), 123:(77,89), 252:(80,89), 312:(80,89),
                 314:(77,89), 335:(77,89), 364:(78,89)}
        rows = {}
        for n, dates_expected in dates.items():
            row = REPORTS[n]
            self.assertEqual((row["placed"], row["paid"]), dates_expected)
            rows[n] = replace(report(n, request=request(n)), count_root=row["count_root"],
                              scientific_root=row["scientific_root"])
        paths = {n:self.retain(r) for n,r in rows.items()}
        # Eight unplaced active records force the relevant reports off page 1.
        waiting = [report(n) for n in range(8000,8008)]
        for r in waiting:
            self.retain(r)
        archives = {}
        for i in range(3):
            active = self.retain(report(9000+i))
            cold = active.rename(active.with_name(active.name+".settled"))
            archives[cold] = cold.read_bytes()
        for height in (77,78,80):
            members = [r for n,r in rows.items() if dates[n][0] == height]
            self.send_batch(self.batch(self.b, members, height), self.a)
        if restart:
            self.a.open_audits.stop()
            self.a = self.peer(f.OWNER)
            self.owner = self.miner(self.a, f.OWNER)
        self.a.pages.clear()
        self.owner.open_audit_round(self.core.head)
        self.assertEqual(self.core.height, 87)
        pages = self.a.pages
        self.assertEqual(list(map(len, pages)), [8,8,1])
        offered = sum(pages, [])
        self.assertEqual(len(set(offered)), 17)
        self.assertTrue({r.request for r in waiting} <= set(offered))
        self.assertEqual(len(set(offered) & {p.name[:64] for p in archives}), 1)
        held = {p:p.read_bytes() for p in (old_file, *paths.values())}
        # First offer of every member must occur within this first work round.
        first_offer = {n:offered.index(r.request)//8+1 for n,r in rows.items()}
        self.assertEqual(first_offer, {304:2,252:2,364:2,314:2,335:2,312:2,123:3})
        self.assertEqual(set(self.a.open_audits.openings) - self.core.settled,
                         {subject(r, False) for r in rows.values()}, self.notes[:3])
        receiver = OpeningKind(service)
        receipts = {prior.request:prior_receipt}
        for height in (88,89):
            group = set()
            for n,r in rows.items():
                if dates[n][1] != height:
                    continue
                key = subject(r, False)
                op, data = self.a.open_audits.openings[key]
                self.assertEqual(op.beacon, BLOCKS[dates[n][0]+1])
                self.assertEqual([list(p) for p in op.partitions],
                                 [job["samples"] for job in REPORTS[n]["jobs"]])
                self.assertIs(receiver.verify(data), True)
                receiver.deliver(data)
                group.add(key)
            self.assertEqual(len(group), 1 if height == 88 else 6)
            self.finish(group)
            self.assertEqual(self.core.height, height)
            receipts.update({key:service.receipt_pieces[key] for key in group})
            self.assertEqual(service.receipt_pieces, receipts)
            self.assertEqual(self.core.settled, set(receipts))
            self.assertEqual(len(set(receipts.values())), len(receipts))
        self.owner.open_audit_round(self.core.head)
        self.assertEqual({p:p.read_bytes() for p in held}, held)
        self.core.move(89+SETTLE_DEPTH)
        self.owner.open_audit_round(self.core.head)
        for path, data in held.items():
            self.assertEqual(path.with_name(path.name+".settled").read_bytes(), data)
        self.assertEqual({p:p.read_bytes() for p in archives}, archives)
        self.assertIsNone(service.collect())

    def test_owner_continues(self):
        self.replay(False)

    def test_owner_restarts_after_placement(self):
        self.replay(True)
