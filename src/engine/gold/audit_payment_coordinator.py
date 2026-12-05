
"""Build certificates from the same verified audit ledger Core uses for payments."""
from base64 import b64decode
from dataclasses import dataclass
import json
from pathlib import Path
from tempfile import NamedTemporaryFile

from certified_audit_pages import AuditPaymentPages, reconcile_verified_slots
from gold_ticket_plan import GoldTicketPlan
from ticket_intent import scoped_audit_challenge


@dataclass(frozen=True)
class SettlementProposal:
    genesis: str
    parent: str
    cutoff: int
    pages: AuditPaymentPages
    page: int

    @property
    def approval_work(self):
        return self.pages.signing_work(self.cutoff)[::-1].hex()

    def certificate(self, approvals=()):
        """Continue an authorized cursor or open it with the agreed approvals."""
        if self.page:
            if approvals:
                raise ValueError("A continuing settlement does not take new approval votes")
            return self.pages.for_gold(self.page)
        return self.pages.for_gold(0, cutoff_golds=self.cutoff, approvals=approvals)


def native_proposal(rpc, parent, *, batch_size=1000):
    """Use one exact native parent for all credit batches."""
    def read(offset):
        row = rpc("getpgnauditpaymentstate", [parent, offset, batch_size])
        if row.get("schema") != "PGN_NATIVE_AUDIT_PAYMENT_STATE_V1" or row.get("parent") != parent:
            raise ValueError("The audit payment snapshot moved")
        return row

    first = read(0)
    pot, size, total = int(first["pot_atomic"]), first["page_outputs"], first["total_credits"]
    if not pot or not total:
        if first["active_root"]:
            raise ValueError("An active audit payment has lost its source credits")
        return None
    if type(total) is not int or total < 0:
        raise ValueError("Invalid native audit credit count")
    scope = {key: value for key, value in first.items() if key != "credits"}
    credits = []
    data = first
    while True:
        batch = data["credits"]
        if not batch or len(credits) + len(batch) > total:
            raise ValueError("Native audit payment credits are incomplete")
        for request, slot, actor in batch:
            # Keep the request-ID encoding used by the accepted Gold settlement.
            credits.append((bytes.fromhex(request), slot, bytes.fromhex(actor)))
        if len(credits) == total:
            break
        data = read(len(credits))
        if {key: value for key, value in data.items() if key != "credits"} != scope:
            raise ValueError("Native audit payment cursor changed between batches")
    distinct = reconcile_verified_slots(credits)
    if len(distinct) != total:
        raise ValueError("Native audit payment state repeated a credit")
    pages = AuditPaymentPages.from_verified_slots(distinct, pot, size)
    cursor = first["next_output"]
    if type(cursor) is not int or cursor < 0 or cursor % size or cursor >= pages.recipients:
        raise ValueError("Native continuation is outside the grouped payment pages")
    if cursor:
        if first["active_root"] != pages.root[::-1].hex():
            raise ValueError("Retained audit payments differ from the accepted opening")
    elif first["active_root"]:
        raise ValueError("Native audit payment cursor is missing its next output")
    return SettlementProposal(first["genesis"], parent, first["cutoff_golds"], pages, cursor // size)


def approved_certificate(proposal, actors, approvals, verify):
    """Use the incumbent quorum and verify each vote for the exact parent and allocation."""
    if proposal.page:
        return proposal.certificate()
    quorum = len(actors) * 2 // 3 + 1
    checked = []
    for index, actor in enumerate(actors):
        signature = approvals.get(actor)
        if signature is None:
            continue
        challenge = scoped_audit_challenge(proposal.genesis, proposal.approval_work, proposal.parent, actor)
        if verify(actor, signature, challenge) is not True:
            raise ValueError("Invalid incumbent audit settlement approval")
        checked.append((index, b64decode(signature, validate=True)))
    if len(checked) < quorum:
        return None
    return proposal.certificate(checked[:quorum])



def active_actors(rpc, parent):
    anchor = rpc("getpgngoldticketplan", [parent])
    if anchor["head_hash"] != parent:
        raise ValueError("Gold roster moved while preparing an audit payment")
    return GoldTicketPlan.from_hex(anchor["plan"]).actors


def sign_local_approval(rpc, *, genesis, parent, work, actor, sign):
    """Sign only a commitment independently reconstructed from this node."""
    proposal = native_proposal(rpc, parent)
    if (proposal is None or proposal.page or proposal.genesis != genesis
            or proposal.approval_work != work or actor not in active_actors(rpc, parent)):
        raise ValueError("The audit approval does not match the local native payment window")
    challenge = scoped_audit_challenge(genesis, work, parent, actor)
    return sign(actor, challenge)


def prepare_at_head(rpc, parent, approve, verify, path):
    """Atomically stage a certificate only while the same native Gold parent is active."""
    proposal = native_proposal(rpc, parent)
    if proposal is None:
        return False
    if proposal.page:
        payout = proposal.certificate()
    else:
        actors = active_actors(rpc, parent)
        approvals = approve(proposal.genesis, parent, proposal.approval_work, actors)
        payout = approved_certificate(proposal, actors, approvals, verify)
        if payout is None:
            return False
    record = dict(genesis=proposal.genesis, parent=parent, payout=payout)
    body = (json.dumps(record, separators=(",", ":"), sort_keys=True) + "\n").encode()
    path = Path(path)
    if path.is_file() and path.read_bytes() == body:
        return rpc("getbestblockhash", []) == parent
    with NamedTemporaryFile(dir=path.parent, prefix=".audit-payment-", delete=False) as pending:
        pending.write(body)
        temporary = Path(pending.name)
    try:
        if rpc("getbestblockhash", []) != parent:
            return False
        temporary.replace(path)
        return True
    finally:
        temporary.unlink(missing_ok=True)
