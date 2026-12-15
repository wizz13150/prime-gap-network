"""Les deux anciennes réponses deviennent inutilisables si la balise change à hauteur égale."""
from incident_gold_reorg import AuditFork, data


class D10(AuditFork):
    def test_old_slots_with_new_beacon_and_identical_ticket(self):
        self.mine_until(78)
        self.opening.deliver(self.data)
        def response(opening):
            answers = data.open_gold_audits.answer(opening, data.AUDITOR, lambda i: data.COUNTS[i], data.sign)
            self.assertEqual({a["slot"] for a in answers}, {0, 1})
            return self.answer.encode(data.CHAIN, opening, data.AUDITOR, answers)
        old = response(self.open)
        self.assertIs(self.answer.verify(old), True)
        self.change_tip("fe" * 32, beacon="ac" * 32)
        fresh = data.open_audit(self.report, self.core.beacon, data.CHALLENGER, data.sign,
                                data.FakeCountProof(), nonce="33" * 32)
        new = self.opening.encode(data.CHAIN, fresh)
        self.assertIs(self.opening.verify(new), True)
        self.opening.deliver(new)
        self.answer.deliver(old)
        self.assertFalse(self.answer.pieces())
        current = response(fresh)
        self.assertIs(self.answer.verify(current), True)
        self.answer.deliver(current)
        self.assertEqual(self.answer.pieces(), [current])
