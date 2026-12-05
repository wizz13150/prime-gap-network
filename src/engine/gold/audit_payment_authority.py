"""Approve and stage grouped payments using the enrolled Core on each relay."""

from audit_payment_coordinator import native_proposal, prepare_at_head, sign_local_approval


class AuditPaymentAuthority:
    def __init__(self, core, signer, path):
        self.rpc = core.call
        self.genesis = core.genesis
        self.signer = signer
        self.path = path

    def vote(self, genesis, parent, commitment):
        if genesis != self.genesis:
            raise ValueError("Audit payment vote belongs to a different network")
        actor = self.signer.script
        signature = sign_local_approval(self.rpc, genesis=genesis, parent=parent,
                                        work=commitment, actor=actor, sign=self.signer.sign)
        return {actor: signature}

    def stage(self, genesis, parent, approvals):
        if genesis != self.genesis:
            raise ValueError("Audit payment certificate belongs to a different network")

        def agreed_votes(chain, approved_parent, commitment, actors):
            if chain != genesis or approved_parent != parent or not approvals.keys() <= set(actors):
                raise ValueError("Audit payment approval is outside the current voting roster")
            return approvals

        return prepare_at_head(self.rpc, parent, agreed_votes, self.signer.verify, self.path)


def stage_on_relays(local, peers):
    """Use one publisher, with every opening independently approved on each relay."""
    parent = local.rpc("getbestblockhash", [])
    proposal = native_proposal(local.rpc, parent)
    if proposal is None:
        return parent, "no_payment_due"
    authorities = (local, *peers)
    approvals = {}
    if not proposal.page:
        for authority in authorities:
            vote = authority.vote(proposal.genesis, parent, proposal.approval_work)
            if len(vote) != 1 or approvals.keys() & vote.keys():
                raise ValueError("Audit payment approval needs a distinct incumbent")
            approvals.update(vote)
    staged = [authority.stage(proposal.genesis, parent, approvals) for authority in authorities]
    return parent, "staged" if all(staged) else "deferred"
