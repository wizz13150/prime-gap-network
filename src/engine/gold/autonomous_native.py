"""The native engine behind the audits that no longer need the ticket's miner.

A miner deposits with its report one witness per centile, read from the gaps its search has
just retained. An auditor searches its four centiles as native tickets, exactly as today's
audits do, and reads the same witness from its own result.
"""
from contextlib import nullcontext
from pathlib import Path

from autonomous_rounds import AutonomousWorker
from gap_witness import audit_witness, centile_bounds, ticket_witnesses
from gold_chain_rules import open_audit_seed, rules_for
from native_audit_partitions import native_audit_counts, prepare_native_audit

CENTILES = 4
MAX_TICKET = 10**15  # four times a ticket: an auditor never starts an unbounded search


class NativeAutonomousWorker(AutonomousWorker):
    """The four centiles of one slot, in one native batch. The bounds come from the Core draw of the node
    that hands the audit: a wrong bound only gives a proof that the deposit refuses."""

    def __init__(self, state, curve=None):
        if curve is None:
            import witness_curve as curve
        super().__init__(curve, None, None)
        self.folder = Path(state) / "tickets"

    def accepts_interval(self, number, start, end):
        return 0 < start < end <= start + MAX_TICKET

    def samples(self, worker, task):
        job, report = task.job, task.job.placed.deposit.report
        if task.target is None:
            raise ValueError("The audit has no merit target")
        indices = job.draw.partitions[task.slot]
        bounds = {index: centile_bounds(job.start, job.end, index) for index in indices}
        seed = open_audit_seed(report.chain, job.draw.beacon, report.request, report.identity[::-1].hex())
        assignment = dict(request_id=report.request, ticket_id=report.request, range=str(report.range_number),
                          slot=task.slot, attempt=0,
                          ranges=[dict(index=i, start=str(bounds[i][0]), end=str(bounds[i][1])) for i in indices],
                          audit_seed=seed, target_numerator=task.target[0], target_denominator=task.target[1])
        _, jobs = prepare_native_audit(assignment, centiles=CENTILES)
        scene = dict(assignment, audit_beacon=job.draw.beacon, audit_subject=job.placed.subject)
        with worker.observe(scene, jobs) if worker.observe else nullcontext():
            counts = native_audit_counts(jobs, worker.run_jobs(jobs), centiles=CENTILES)
        found = {index: audit_witness(self.folder / native["ticket_id"], *bounds[index], count)
                 for index, native, count in zip(indices, jobs, counts, strict=True)}

        def sample(start, end, index):
            if (start, end) != (job.start, job.end):
                raise ValueError("Different audited interval")
            return found[index]
        return sample


def autonomous_reports(chain, state):
    """What a miner's cycle needs to deposit its witnesses. Empty on a chain without these audits."""
    if not rules_for(chain).autonomous_audits_from:
        return {}
    import witness_curve

    def completed_centiles(work, computed):
        return ticket_witnesses(Path(state) / "tickets" / work["ticket"], int(computed["start"]),
                                int(computed["end"]), computed["counts"])
    return dict(autonomous_curve=witness_curve, completed_centiles=completed_centiles)


def autonomous_auditor(chain, state):
    return NativeAutonomousWorker(state) if rules_for(chain).autonomous_audits_from else None
