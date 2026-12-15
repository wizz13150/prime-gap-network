"""Real ticket 569 on chain 093328ec. The subject differs from the original request."""
import unittest
import test_ticket_audit_confirmed as t


class Confirmation(unittest.TestCase):
    def test_receipt_h71_still_closes_the_request_at_h77(self):
        gateway=t.Gateway(t.ticket_view())
        batch=object.__new__(t.CompactGoldBatches)
        batch.gateway=gateway
        self.assertNotEqual(t.SUBJECT,t.REQUEST)
        for h in (71,77,78):
            tip=f"{h:064x}"
            gateway.view["state"]["bestblockhash"]=tip
            row=batch._confirmed_report(tip,t.REQUEST,t.OWNER)
            self.assertEqual((row["height"],row["block"],row["report_root"]),(71,t.BLOCK,t.ROOT))
        gateway.view["audits"][0]["audited"]=False
        tip="af"*32
        gateway.view["state"]["bestblockhash"]=tip
        self.assertIsNone(batch._confirmed_report(tip,t.REQUEST,t.OWNER))
