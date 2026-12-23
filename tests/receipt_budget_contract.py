"""The receipt request of a Gold, checked by the real client before a simulated transport answers.

A plain Mock accepted any byte budget: when blocks went to 2 MB, every Gold asked for more than the client allows,
no block could be made, and no test saw it (bench of 23 Dec 2026). Use it as side_effect of collect_compact_receipts.
"""
from types import SimpleNamespace
from unittest.mock import DEFAULT


def real_receipt_request(head, winner, max_bytes, *, include_gateway=False):
    from light_work_client import LightWorkClient

    def exchange(*args):
        return dict(ready=True, head_hash=head, receipt=None), ("offline",)

    transport = SimpleNamespace(_exchange_with_gateway=exchange, _exchange=lambda *args: exchange(*args)[0])
    LightWorkClient.collect_compact_receipts(transport, head, winner, max_bytes, include_gateway=include_gateway)
    return DEFAULT
