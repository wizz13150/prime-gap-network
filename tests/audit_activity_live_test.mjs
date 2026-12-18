import assert from 'node:assert/strict';
import { AuditActivityModel, auditRailMarkers, liveAuditMarkers } from '../assets/audit3d/audit_activity_model.mjs';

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
// Horizon sends each report's stage (the ticket table's mapping); the rail never derives one.
const atlas = { ...live.state, details_truncated: false, details: [],
    report_stages: { [id(3)]: 'pending_audits', [request]: 'audits_assigned' } };
assert.deepEqual(liveAuditMarkers({ ...atlas, report_stages: {} }, live), []);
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
assert.deepEqual(liveAuditMarkers({ ...atlas, report_stages: { [request]: 'audits_passed' } }, view([receipt])).map(x => x.stage), ['audits_passed']);
const settled = { ...receipt, jobs: receipt.jobs.map(job => ({ ...job, passed_height: 33 })) };
completion.observe(view([], [settled], 33), { now: 200 });
assert.deepEqual(completion.take(200), []);

const atGenesis = new AuditActivityModel();
const genesisView = rows => ({ ...view(rows, [], 0), rebase: true });
atGenesis.observe(genesisView([]), { now: 0 });
atGenesis.observe(genesisView([report({ ...liveJob, issued: 0, state: 'assigned' })]), { now: 100 });
assert.equal(atGenesis.take(100)[0].kind, 'assigned');

// The ticket table's stage is the rail's stage for every ticket of the table page:
// over a native detail, over a live sample row, and for a ticket neither lists.
const tableAtlas = {
    ...atlas,
    details: [{ request: id(7), start: '70', end: '80', stage: 'audits_passed' },
              { request: id(8), start: '80', end: '90', stage: 'pending_audits' }],
    ticket_stages: ['assigned', 'pending_audits', 'audits_assigned', 'audits_passed', 'audit_failed']
        .map((stage, index) => ({ request: id(10 + index), start: String(100 + 10 * index), end: String(110 + 10 * index), stage }))
        .concat([{ request: id(8), start: '80', end: '90', stage: 'audits_assigned' },
                 { request, start: '10', end: '20', stage: 'audits_assigned' }]),
};
const railStages = new Map(auditRailMarkers(tableAtlas, live).map(row => [row.request, row.stage]));
for (const row of tableAtlas.ticket_stages) assert.equal(railStages.get(row.request), row.stage);
assert.equal(railStages.get(id(7)), 'audits_passed');
assert.equal(railStages.get(id(3)), 'pending_audits');
const offAnchor = new Map(auditRailMarkers({ ...tableAtlas, bestblockhash: id(999) }, live).map(row => [row.request, row.stage]));
for (const row of tableAtlas.ticket_stages) assert.equal(offAnchor.get(row.request), row.stage);
// A committed ticket keeps the assigned lane and carries the table's blue (Alex, 18 Dec 2026).
const shaded = auditRailMarkers({ ...tableAtlas, ticket_stages: tableAtlas.ticket_stages.map(row => row.stage === 'audits_assigned' ? { ...row, shade: 'audits_committed' } : row) }, live);
const blue = shaded.find(row => row.shade === 'audits_committed');
assert.ok(blue && blue.stage === 'audits_assigned');
assert.equal(shaded.filter(row => row.shade).length, tableAtlas.ticket_stages.filter(row => row.stage === 'audits_assigned').length);
assert.ok(shaded.every(row => !row.shade || row.stage === 'audits_assigned'));
console.log('PASS audit activity live markers and table stages');
