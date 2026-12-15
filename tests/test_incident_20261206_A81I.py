"""H81. No privileged issuer survives. Two light auditors use the last full node."""
from incident_audits_grants import Grants, f


class EqualNodes(Grants):
    def test_rotate_the_last_running_full_node(self):
        for h, owner in enumerate((f.OWNER, f.OUTSIDER, "0014" + "55"*20), 81):
            peers = [self.peer(actor) for actor in (f.OWNER, f.OUTSIDER, "0014" + "55"*20)]
            self.core.move(h-1)
            self.assertEqual(len({p._head()['head_hash'] for p in peers}), 1)
            for p in peers:
                if p.work_signer.script != owner:
                    p.open_audits.stop()
            self.settle_alone(owner, h)
        self.assertEqual(len(self.core.settled), 3)
