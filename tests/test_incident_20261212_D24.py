"""The active miner reloads its local trust file during the same Work request."""
from incident_audits_tls import LocalLink, work


class RenewAtSameKey(LocalLink):
    def test_running_client_renews_once_and_keeps_same_key(self):
        self.assertTrue(self.ask()['ready'])
        before = self.der
        self.renew(0)
        self.assertNotEqual(before, self.der)
        self.assertEqual(work.certificate_key_pin(self.der), self.pin)
        self.assertTrue(self.ask()['ready'])
        self.assertTrue(self.ask()['ready'])
        self.assertEqual(len(self.attempts), 4)
        self.assertIs(self.attempts[0], self.attempts[1])
        self.assertIsNot(self.attempts[1], self.attempts[2])
        self.assertIs(self.attempts[2], self.attempts[3])
