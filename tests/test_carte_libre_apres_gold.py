"""Alex, 22 Dec 2026: after a Gold, the card never stands still while its block is sent.

Bench zero-doublon55 (21 Dec 2026, 3:39): E03 found a Gold and its card stopped for 23 s: certificate, block, inclusion
looks, rosettes, then the next audit. The card may only wait for its report to be staged: until then the node keeps
the ticket (one live ticket per card), and the certificate comes first (test_gold_before_stage: a Gold never goes to
another miner's batch). An audit this card already holds runs during that time.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_carte_libre_apres_gold.py
"""
import tempfile
from threading import Event
from time import monotonic, sleep
from types import SimpleNamespace
import unittest

from test_pause_entre_deux_tickets import LOOK, Miner

SUBMISSION = 12.0  # certificate checks, block, inclusion looks and rosettes, after the report is staged
CERTIFICATE = 8.0  # before the report is staged


class GoldMiner(Miner):
    def __init__(self, folder, *, before=0.0, after=0.0, audit=False):
        super().__init__(folder)
        self.before, self.after, self.held, self.sent = before, after, audit, Event()
        self.handoff.autonomous = SimpleNamespace(audit_ahead=lambda *a, **k: None) if audit else None
        if audit:
            self.handoff.rebind_held_reports = lambda stopping: None

    def take(self, cancelled, limit, prepared, *, expected_head=None):
        # The relays hold one audit once the first ticket is being searched.
        if self.held and any(name == "search 0" for name, _ in self.events):
            self.held = False
            return (SimpleNamespace(expires_at=None),)
        return ()

    def publish(self, anchor, number, work, root, announce=True):
        if number:
            return self.node.stage(work["ticket"])
        sleep(self.before)
        self.node.stage(work["ticket"])
        self.miner._report_staged(work["ticket"])  # as publish_compact, before the Gold's quote, proof and block
        sleep(self.after)
        self.sent.set()


class CardFreeAfterAGold(unittest.TestCase):
    def run_miner(self, **options):
        with tempfile.TemporaryDirectory() as folder:
            return GoldMiner(folder, **options).run()

    def test_the_next_ticket_starts_while_the_block_is_sent(self):
        miner = self.run_miner(after=SUBMISSION)
        idle = miner.at("search 1") - miner.at("end 0")
        print(f"\nBlock sent in {SUBMISSION} s, card idle {idle:.2f} s")
        self.assertLess(idle, 1.5)

    def test_a_held_audit_runs_while_the_certificate_is_built(self):
        miner = self.run_miner(before=CERTIFICATE, audit=True)
        idle = miner.at("audit") - miner.at("end 0")
        print(f"\nCertificate built in {CERTIFICATE} s, card idle {idle:.2f} s before its audit")
        self.assertLess(idle, 1.5)

    def test_without_an_audit_the_card_waits_for_the_stage_and_no_longer(self):
        miner = self.run_miner(before=CERTIFICATE)
        staged = miner.node.staged[f"{0:064x}"]
        late = miner.at("search 1") - staged
        print(f"\nCard idle {late:.2f} s after its report was staged")
        self.assertLess(late, LOOK + 1.0)  # one look for audits at most


if __name__ == "__main__":
    unittest.main(verbosity=2)
