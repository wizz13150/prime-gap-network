import assert from 'node:assert/strict';
import { AuditActivityModel, liveAuditMarkers } from '../assets/audit3d/audit_activity_model.mjs';

const id = number => number.toString(16).padStart(64, '0');
const request = id(2);
const liveJob = { slot: 0, attempt: 0, actor: '0014', issued: 32, expired: false, lease_deadline: 1700000000 };
const report = (job, audited = false) => ({ request_id: request, audited, jobs: [job], start: '10', end: '20' });
const view = (live = [], confirmed = [], height = 32) => ({
    schema: 'PGN_AUDIT_ACTIVITY_V1', scope: 'global_counts_with_bounded_public_job_rows',
    state: { genesis: id(1), bestblockhash: id(100 + height), height },
    rebase: false, truncated: false,
    totals: { active_reports: 0, active_jobs: 0, recent_reports: confirmed.length,
        passed_audits_since_height: confirmed.length, selected_active_reports: 0,
        selected_recent_reports: confirmed.length },
    audits: confirmed, live_audits: { rows: live, truncated: false },
});

const model = new AuditActivityModel();
model.observe(view(), { now: 0 });
model.observe(view([report({ ...liveJob, state: 'assigned' })]), { now: 100 });
assert.equal(model.take(100)[0].kind, 'assigned');
model.observe(view([report({ ...liveJob, state: 'committed' })]), { now: 200 });
assert.equal(model.take(200)[0].kind, 'committed');
model.observe(view(), { now: 300 });
assert.deepEqual(model.take(300), []);
model.observe(view([], [report({ ...liveJob, state: 'passed', passed_height: 33 }, true)], 33), { now: 400 });
assert.equal(model.take(400)[0].kind, 'passed');
assert.throws(() => model.observe(view([report({ ...liveJob, state: 'passed' })]), { now: 500 }), /gateway audit lease/);

const live = view([
    { request_id: id(3), audited: false, jobs: [], start: '20', end: '30' },
    report({ ...liveJob, state: 'assigned' }),
]);
const atlas = { ...live.state, details_truncated: false, details: [] };
assert.deepEqual(liveAuditMarkers(atlas, live).map(row => [row.request, row.stage]), [
    [id(3), 'pending_audits'],
    [request, 'audits_assigned'],
]);
assert.deepEqual(liveAuditMarkers({ ...atlas, bestblockhash: id(999) }, live), []);

const receiptJob = { slot: 0, attempt: 0, actor: '0014', issued: 32, expired: false, state: 'passed' };
const receipt = { ...report(receiptJob, true), jobs: [receiptJob, { ...receiptJob, slot: 1, actor: '0015' }] };
const completion = new AuditActivityModel();
completion.observe(view([report({ ...liveJob, state: 'assigned' })]), { now: 0 });
completion.observe(view([receipt]), { now: 100 });
assert.deepEqual(completion.take(100).map(event => [event.slot,event.kind]), [[0,'passed'],[1,'passed']]);
assert.deepEqual(liveAuditMarkers(atlas, view([receipt])).map(x => x.stage), ['audits_passed']);
const settled = { ...receipt, jobs: receipt.jobs.map(job => ({ ...job, passed_height: 33 })) };
completion.observe(view([], [settled], 33), { now: 200 });
assert.deepEqual(completion.take(200), []);

const atGenesis = new AuditActivityModel();
const genesisView = rows => ({ ...view(rows, [], 0), rebase: true });
atGenesis.observe(genesisView([]), { now: 0 });
atGenesis.observe(genesisView([report({ ...liveJob, issued: 0, state: 'assigned' })]), { now: 100 });
assert.equal(atGenesis.take(100)[0].kind, 'assigned');
