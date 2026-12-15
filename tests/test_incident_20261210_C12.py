"""Robert C12 — replay the two witness refusals through submit, including SQLite retry."""
import unittest
from types import SimpleNamespace
import test_expired_self_reports as f
import planned_gold_settlement as gold


class C12(unittest.TestCase):
    restart = f.Expiry.restart
    setUp = f.Expiry.setUp
    payload = f.Expiry.payload
    stage = f.Expiry.stage
    batch = f.Expiry.batch

    def test_refused_witness_preserves_receipts_and_winner(self):
        # The historical prefixes identify the cases, not reconstructed report hashes.
        self.exercise(26, "e696")

    def test_second_report(self):
        self.exercise(59, "d5cdbb")

    def exercise(self, number, name):
        def script(tag, body):
            return (b"\x6a" + gold.push(tag) + gold.push(body)).hex()

        with self.subTest(case=name):
            self.g.tip = f.PARENT
            piece = self.stage(f.reservation(number))
            root = self.batch(piece)
            req = piece.request
            proof = script(b"PGNPROOF-UNAPPROVED-1", gold.SCIENCE_BLOCK + gold._id(req))
            claim = script(gold.CLAIM_TAG, gold._id(req))
            receipts = script(gold.RECEIPT_TAG, bytes.fromhex("ab" * 32))
            self.db.execute("""INSERT INTO genesis_gold_publications
                (genesis,request_id,parent,root) VALUES (?,?,?,?)""", (f.CHAIN, req, f.PARENT, root))
            self.db.commit()
            witness = name + "00" * 32
            self.g.open_audits = SimpleNamespace(collect=lambda *a, **k: witness)
            block = f"{number:064x}"
            attempts, submissions = [], []
            core = f.Gateway._call

            def call(op, args):
                if op == "getpgnscientifictemplate":
                    attempts.append(args)
                    if args[10] is not None:
                        raise gold.CoreObservationError("Early Gold receipts not qualified")
                    return dict(work_verified=True, accepted=False, parent=f.PARENT,
                                height=22, hash=block, block=block)
                if op == "submitblock":
                    submissions.append(args)
                    self.g.tip = block
                    return None
                return core(self.g, op, args)

            self.g._call = call
            data = dict(head_hash=f.PARENT, request_id=req, commitment=root, proof=proof,
                        claim=claim, audit_receipts=receipts)
            for _ in range(2):
                result = self.settlement.submit(data)
                self.assertEqual((result["block"], result["accepted"]), (block, True))
            self.assertEqual(len(attempts), 2)
            self.assertEqual([x[10] for x in attempts], [witness, None])
            self.assertEqual(attempts[0][:10], attempts[1][:10])
            self.assertEqual(attempts[1][4:7], [claim, root, receipts])
            self.assertEqual(submissions, [[block]])
