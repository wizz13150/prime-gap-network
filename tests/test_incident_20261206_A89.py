"""Replay archived answers before, then after, the matching opening. Synthetic identifiers."""
import unittest
import test_relay_open_audits as f


class Archive(unittest.TestCase):
    def test_16_and_85_never_certified_from_unbound_answers(self):
        for number in (16,85):
            fixture=f.RelayOpenAuditsTest()
            fixture.setUp()
            self.addCleanup(fixture.doCleanups)
            request=f"{number:064x}"
            fixture.core.ranges={number-1:request}
            fixture.opening=f.open_audit(f.report(request,number-1), f.BEACON, f.CHALLENGER,
                                          f.sign, f.FakeCountProof(), nonce="9a"*32)
            fixture.data=f.OpeningKind.encode(f.CHAIN,fixture.opening)
            service,opening,answer,_=f.node(fixture.core,f.CHALLENGER)
            self.addCleanup(service.stop)
            signed=f.AnswerKind.encode(f.CHAIN,fixture.opening,f.AUDITOR,fixture.answers(f.AUDITOR))
            for _ in range(2):
                self.assertIsNone(answer.verify(signed),number)
                self.assertFalse(answer.pieces())
                self.assertFalse(service.receipt_pieces)
            self.assertIs(opening.verify(fixture.data),True)
            opening.deliver(fixture.data)
            self.assertIs(answer.verify(signed),True)
            answer.deliver(signed)
            self.assertEqual(answer.pieces(),[signed])
            answer.deliver(signed)
            self.assertEqual(answer.pieces(),[signed])
